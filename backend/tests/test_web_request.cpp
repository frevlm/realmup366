#include <cassert>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using SocketHandle = SOCKET;
constexpr SocketHandle kInvalidSocket = INVALID_SOCKET;
inline void close_socket(SocketHandle s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using SocketHandle = int;
constexpr SocketHandle kInvalidSocket = -1;
inline void close_socket(SocketHandle s) { close(s); }
#endif

#include <openssl/evp.h>

#include "upstream.hpp"
#include "web_request.hpp"

using up366::collector::DesktopEndpoints;
using up366::collector::FormContext;
using up366::collector::UpstreamError;

namespace {

std::string lower(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string trim(std::string s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.erase(s.begin());
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.pop_back();
  return s;
}

bool is_hex(const std::string& s, size_t len, bool upper_only, bool lower_only) {
  if (s.size() != len) return false;
  for (unsigned char c : s) {
    if (!std::isxdigit(c)) return false;
    if (upper_only && std::isalpha(c) && !std::isupper(c)) return false;
    if (lower_only && std::isalpha(c) && !std::islower(c)) return false;
  }
  return true;
}

std::string md5_hex(const std::string& value) {
  unsigned char digest[EVP_MAX_MD_SIZE];
  unsigned int size = 0;
  assert(EVP_Digest(value.data(), value.size(), digest, &size, EVP_md5(), nullptr) == 1);
  constexpr auto hex = "0123456789abcdef";
  std::string out;
  out.reserve(size * 2);
  for (unsigned int i = 0; i < size; ++i) {
    out += hex[digest[i] >> 4];
    out += hex[digest[i] & 0x0f];
  }
  return out;
}

struct CapturedRequest {
  std::string request_line;
  std::map<std::string, std::string> headers;
  std::string body;
};

struct MockReply {
  int status = 200;
  std::vector<std::string> headers;
  std::string body;
};

class LoopbackServer {
 public:
  explicit LoopbackServer(std::vector<MockReply> replies) : replies_(std::move(replies)) {
#ifdef _WIN32
    WSADATA wsa{};
    assert(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
#endif
    listen_fd_ = socket(AF_INET, SOCK_STREAM, 0);
    assert(listen_fd_ != kInvalidSocket);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    assert(bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    assert(listen(listen_fd_, 8) == 0);

    socklen_t len = sizeof(addr);
    assert(getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&addr), &len) == 0);
    port_ = ntohs(addr.sin_port);

    thread_ = std::thread([this] { serve(); });
  }

  ~LoopbackServer() {
    if (thread_.joinable()) thread_.join();
    if (listen_fd_ != kInvalidSocket) close_socket(listen_fd_);
#ifdef _WIN32
    WSACleanup();
#endif
  }

  std::string origin() const { return "http://127.0.0.1:" + std::to_string(port_); }
  const std::vector<CapturedRequest>& requests() const { return requests_; }

 private:
  static bool recv_all(SocketHandle fd, std::string& out, size_t max_bytes) {
    char buf[4096];
    while (out.size() < max_bytes) {
      const auto n = recv(fd, buf, sizeof(buf), 0);
      if (n <= 0) return false;
      out.append(buf, static_cast<size_t>(n));
      const auto header_end = out.find("\r\n\r\n");
      if (header_end == std::string::npos) continue;
      size_t content_length = 0;
      std::istringstream hs(out.substr(0, header_end));
      std::string line;
      std::getline(hs, line);
      while (std::getline(hs, line)) {
        const auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        if (lower(trim(line.substr(0, colon))) == "content-length") {
          content_length = static_cast<size_t>(std::stoul(trim(line.substr(colon + 1))));
        }
      }
      if (out.size() >= header_end + 4 + content_length) return true;
    }
    return false;
  }

  static CapturedRequest parse(const std::string& raw) {
    CapturedRequest req;
    const auto header_end = raw.find("\r\n\r\n");
    std::istringstream hs(raw.substr(0, header_end));
    std::getline(hs, req.request_line);
    req.request_line = trim(req.request_line);
    std::string line;
    while (std::getline(hs, line)) {
      const auto colon = line.find(':');
      if (colon == std::string::npos) continue;
      req.headers[lower(trim(line.substr(0, colon)))] = trim(line.substr(colon + 1));
    }
    if (header_end != std::string::npos) req.body = raw.substr(header_end + 4);
    return req;
  }

  void serve() {
    for (const auto& reply : replies_) {
      SocketHandle fd = accept(listen_fd_, nullptr, nullptr);
      if (fd == kInvalidSocket) break;
      std::string raw;
      assert(recv_all(fd, raw, 65536));
      requests_.push_back(parse(raw));

      std::ostringstream resp;
      resp << "HTTP/1.1 " << reply.status << " OK\r\n";
      for (const auto& h : reply.headers) resp << h << "\r\n";
      resp << "Content-Type: application/json\r\n";
      resp << "Content-Length: " << reply.body.size() << "\r\n";
      resp << "Connection: close\r\n\r\n";
      resp << reply.body;
      const std::string wire = resp.str();
      size_t sent = 0;
      while (sent < wire.size()) {
        const auto n = send(fd, wire.data() + sent, static_cast<int>(wire.size() - sent), 0);
        if (n <= 0) break;
        sent += static_cast<size_t>(n);
      }
      close_socket(fd);
    }
  }

  std::vector<MockReply> replies_;
  std::vector<CapturedRequest> requests_;
  SocketHandle listen_fd_ = kInvalidSocket;
  uint16_t port_ = 0;
  std::thread thread_;
};

std::map<std::string, std::string> parse_form(const std::string& body) {
  std::map<std::string, std::string> out;
  std::istringstream ss(body);
  std::string pair;
  while (std::getline(ss, pair, '&')) {
    const auto eq = pair.find('=');
    if (eq == std::string::npos) continue;
    out[pair.substr(0, eq)] = pair.substr(eq + 1);
  }
  return out;
}

void test_signatures() {
  const auto hash = up366::collector::desktop_login_password_hash("secret", md5_hex);
  const auto expected_hash = md5_hex(md5_hex("secret") + "fa&s*l%$k!fq$k!ld@fjlk");
  assert(hash == expected_hash);
  assert(is_hex(hash, 32, false, true));

  constexpr uint64_t ts_ms = 1700000000123ULL;
  const auto ut = up366::collector::desktop_login_ut("13800138000", hash, ts_ms, md5_hex);
  const auto ts = md5_hex("1700000000123");
  assert(is_hex(ut, 64, false, true));
  assert(ut.substr(0, 10) == ts.substr(0, 10));
  assert(ut.substr(10, 32) == md5_hex("13800138000" + hash + "loginEncryptionParameter" + ts));
  assert(ut.substr(42) == ts.substr(10));
}

void test_header_helpers() {
  const auto login = up366::collector::native_login_headers("ABCDEF0123456789ABCDEF0123456789",
                                                            "0123456789abcdef0123456789abcdef");
  auto has = [](const std::vector<std::string>& headers, const std::string& expected) {
    for (const auto& h : headers) {
      if (h == expected) return true;
    }
    return false;
  };
  assert(has(login, "Authorization;"));
  assert(has(login, "u3t;"));
  assert(has(login, "X-App-Name: student-pc"));
  assert(has(login, "x-requested-with: PC"));
  assert(has(login, "user-agent: PC-Up366-Student 6.14.3"));
  assert(has(login, "Content-Type: application/x-www-form-urlencoded"));
  assert(has(login, "Sec-Fetch-Site: none"));
  assert(has(login, "Sec-Fetch-Mode: no-cors"));
  assert(has(login, "Sec-Fetch-Dest: empty"));

  const auto desktop = up366::collector::form_headers(
      "https://course-api.up366.cn/client/course/list-of-student/v2", FormContext::StudentDesktop);
  assert(has(desktop, "User-Agent: PC-Up366-Student 6.14.3"));
  assert(has(desktop, "Accept: */*"));
  assert(has(desktop, "Referer: https://student.up366.cn/"));
  assert(!has(desktop, "Custom-Agent: student-web-6.12.1"));

  const auto report = up366::collector::form_headers(
      "https://user-report-api.up366.cn/client/user/study-task/task-test/report-v2",
      FormContext::ReportWeb);
  assert(has(report, "Origin: https://report1.up366.cn"));
  assert(has(report, "Referer: https://report1.up366.cn/"));
}

void test_native_login_wire_success() {
  LoopbackServer server({
      {
          200,
          {
              "Set-Cookie: CASTGC=mock_tgc_value; Path=/; HttpOnly",
              "Set-Cookie: EXTRA=ok; Path=/",
          },
          R"({"result":{"code":-26,"msg":"ok"},"data":{"tgt":"TGT-MOCK-1","uType":102}})",
      },
      {
          200,
          {},
          R"({"result":{"code":0,"msg":"ok"},"data":{"uid":424242,"utype":102}})",
      },
  });

  const DesktopEndpoints endpoints{server.origin(), server.origin()};
  const auto session = up366::collector::login_student("13800138000", "secret123", endpoints);
  assert(session.uid == 424242);
  assert(session.cookie == "CASTGC=mock_tgc_value; EXTRA=ok");

  assert(server.requests().size() == 2);
  const auto& login_req = server.requests()[0];
  assert(login_req.request_line == "POST /v2/tickets-v3 HTTP/1.1");
  assert(login_req.headers.at("user-agent") == "PC-Up366-Student 6.14.3");
  assert(login_req.headers.at("x-app-name") == "student-pc");
  assert(login_req.headers.at("x-requested-with") == "PC");
  assert(login_req.headers.at("content-type") == "application/x-www-form-urlencoded");
  assert(login_req.headers.contains("authorization"));
  assert(login_req.headers.at("authorization").empty());
  assert(login_req.headers.contains("u3t"));
  assert(login_req.headers.at("u3t").empty());
  assert(is_hex(login_req.headers.at("clientid"), 32, true, false));
  assert(is_hex(login_req.headers.at("u3r"), 32, false, true));
  assert(login_req.headers.at("sec-fetch-site") == "none");
  assert(login_req.headers.at("sec-fetch-mode") == "no-cors");
  assert(login_req.headers.at("sec-fetch-dest") == "empty");
  assert(login_req.headers.at("accept-language") == "en-US");
  assert(login_req.headers.at("cache-control") == "no-cache");
  assert(!login_req.headers.contains("custom-agent"));

  // Matches the 130-byte content-length observed on Windows client 6.14.3 for an 11-digit phone number.
  assert(login_req.body.size() == 130);
  const auto form = parse_form(login_req.body);
  assert(form.at("username") == "13800138000");
  assert(form.at("password") == up366::collector::desktop_login_password_hash("secret123", md5_hex));
  assert(is_hex(form.at("ut"), 64, false, true));

  const auto& user_req = server.requests()[1];
  assert(user_req.request_line == "POST /client/user/currentuser HTTP/1.1");
  assert(user_req.headers.at("user-agent") == "PC-Up366-Student 6.14.3");
  assert(user_req.headers.at("clientid") == login_req.headers.at("clientid"));
  assert(user_req.headers.at("u3t") == "TGT-MOCK-1");
  assert(user_req.headers.at("cookie").find("CASTGC=mock_tgc_value") != std::string::npos);
  assert(user_req.headers.at("cookie").find("EXTRA=ok") != std::string::npos);
  assert(!user_req.headers.contains("custom-agent"));
}

void expect_login_error(const std::vector<MockReply>& replies, int expected_status) {
  LoopbackServer server(replies);
  const DesktopEndpoints endpoints{server.origin(), server.origin()};
  bool threw = false;
  try {
    (void)up366::collector::login_student("13800138000", "wrong", endpoints);
  } catch (const UpstreamError& e) {
    assert(e.status == expected_status);
    threw = true;
  }
  assert(threw);
}

} // namespace

int main() {
  test_signatures();
  test_header_helpers();
  test_native_login_wire_success();

  expect_login_error(
      {{200, {}, R"({"result":{"code":-27,"msg":"bad credentials"}})"}},
      401);
  expect_login_error(
      {{200, {}, R"({"result":{"code":-29,"msg":"rate limited"}})"}},
      429);
  expect_login_error(
      {{200, {"Set-Cookie: CASTGC=x; Path=/"},
        R"({"result":{"code":-26,"msg":"ok"},"data":{"tgt":"TGT-1","uType":101}})"}},
      403);
  expect_login_error(
      {{200, {"Set-Cookie: CASTGC=x; Path=/"},
        R"({"result":{"code":-26,"msg":"ok"},"data":{"uType":102}})"}},
      502);
  expect_login_error(
      {{200, {}, R"({"result":{"code":-26,"msg":"ok"},"data":{"tgt":"TGT-1","uType":102}})"}},
      502);

  std::cout << "web_request_tests passed\n";
  return 0;
}
