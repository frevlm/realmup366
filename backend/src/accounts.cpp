#include "accounts.hpp"

#include <algorithm>
#include <charconv>
#include <vector>

#include "db_queries.hpp"

namespace up366 {
namespace {

constexpr std::string_view kCookieName = "__Host-up366_session";
constexpr size_t kTokenSize = 32;
constexpr size_t kMaxCookieSize = 8192;
constexpr size_t kNonceSize = crypto_aead_xchacha20poly1305_ietf_NPUBBYTES;
constexpr size_t kTagSize = crypto_aead_xchacha20poly1305_ietf_ABYTES;

void respond(httplib::Response& response, int status, const json& body) {
  response.status = status;
  response.set_content(body.dump(), "application/json; charset=utf-8");
}

std::string hex(const unsigned char* bytes, size_t size) {
  std::string output(size * 2 + 1, '\0');
  sodium_bin2hex(output.data(), output.size(), bytes, size);
  output.pop_back();
  return output;
}

bool unhex(std::string_view input, unsigned char* output, size_t size) {
  return input.size() == size * 2 &&
      sodium_hex2bin(output, size, input.data(), input.size(), nullptr, nullptr, nullptr) == 0;
}

std::string new_token() {
  std::array<unsigned char, kTokenSize> bytes{};
  randombytes_buf(bytes.data(), bytes.size());
  return hex(bytes.data(), bytes.size());
}

std::string token_hash(std::string_view token) {
  std::array<unsigned char, kTokenSize> bytes{};
  if (!unhex(token, bytes.data(), bytes.size())) return {};
  std::array<unsigned char, crypto_generichash_BYTES> hash{};
  crypto_generichash(hash.data(), hash.size(), bytes.data(), bytes.size(), nullptr, 0);
  return hex(hash.data(), hash.size());
}

std::string request_token_hash(const httplib::Request& request) {
  const auto header = request.get_header_value("Cookie");
  std::string_view remaining = header;
  while (!remaining.empty()) {
    const auto end = remaining.find(';');
    auto part = remaining.substr(0, end);
    part.remove_prefix(std::min(part.find_first_not_of(" \t"), part.size()));
    if (part.starts_with(kCookieName) && part.substr(kCookieName.size()).starts_with('='))
      return token_hash(part.substr(kCookieName.size() + 1));
    if (end == std::string_view::npos) break;
    remaining.remove_prefix(end + 1);
  }
  return {};
}

void session_cookie(httplib::Response& response, const std::string& token) {
  response.set_header("Set-Cookie", std::string(kCookieName) + "=" + token +
      "; Path=/; HttpOnly; Secure; SameSite=Strict; Max-Age=" + (token.empty() ? "0" : "604800"));
}

std::string password_hash(std::string_view password) {
  std::array<char, crypto_pwhash_STRBYTES> hash{};
  if (crypto_pwhash_str(hash.data(), password.data(), password.size(),
                        crypto_pwhash_OPSLIMIT_INTERACTIVE, crypto_pwhash_MEMLIMIT_INTERACTIVE) != 0)
    throw std::runtime_error("Password hashing failed");
  return hash.data();
}

std::string string_field(const std::string& body, const char* name) {
  const auto object = json::parse(body, nullptr, false);
  const auto it = object.find(name);
  return it != object.end() && it->is_string() ? it->get<std::string>() : "";
}

std::string lowercase(std::string text) {
  for (char& c : text)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return text;
}

bool valid_username_chars(std::string_view username) {
  return username.size() <= 32 &&
      username.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") == std::string_view::npos;
}

std::optional<int64_t> parse_id(std::string_view text) {
  int64_t value{};
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc{} || end != text.data() + text.size() || value < 0) return std::nullopt;
  return value;
}

bool valid_cookie(const std::string& cookie) {
  return !cookie.empty() && cookie.size() <= kMaxCookieSize && cookie.find('=') != std::string::npos &&
      std::all_of(cookie.begin(), cookie.end(), [](unsigned char c) { return c >= 0x20 && c < 0x7f; });
}

// A binding's cookie is sealed with its account and UID as associated data.
std::string binding_owner(int64_t account_id, int64_t uid) {
  return std::to_string(account_id) + ":" + std::to_string(uid);
}

std::string client_ip(const httplib::Request& request) {
  std::string ip = request.get_header_value("X-Real-IP");
  std::erase_if(ip, [](char c) { return c == ' ' || c == '\t'; });
  if (ip.size() > 64 || ip.find_first_not_of("0123456789abcdefABCDEF.:") != std::string::npos) return {};
  return ip;
}

template <class F>
void handle(httplib::Response& response, F&& fn) {
  try {
    fn();
  } catch (const collector::UpstreamError& e) {
    respond(response, e.status, {{"error", e.what()}});
  } catch (const std::exception&) {
    respond(response, 500, {{"error", "账号服务暂时不可用，请稍后重试"}});
  }
}

} // namespace

bool account_write_allowed(const httplib::Request& request) {
  // A cross-origin browser request needs a preflight to send this header.
  return request.get_header_value("X-UP366-Request") == "1";
}

Accounts::Accounts(pg::pool& pool, const std::string& cookie_key) : pool_(pool) {
  if (sodium_init() < 0) throw std::runtime_error("libsodium initialization failed");
  if (!unhex(cookie_key, key_.data(), key_.size()))
    throw std::invalid_argument("UP366_COOKIE_KEY must be 64 hexadecimal characters");
  dummy_hash_ = password_hash(new_token());
}

std::optional<Account> Accounts::authenticate(const httplib::Request& request) {
  const auto hash = request_token_hash(request);
  if (hash.empty()) return std::nullopt;
  pg::conn c(pool_);
  const auto row = db::session_account(c, hash);
  if (!row) return std::nullopt;
  return Account{row->id, row->username, row->is_admin};
}

bool Accounts::allow_attempt(const std::string& key, int limit) {
  std::lock_guard lock(attempts_mutex_);
  const auto now = std::chrono::steady_clock::now();
  std::erase_if(attempts_, [now](const auto& entry) { return entry.second.until <= now; });
  if (const auto existing = attempts_.find(key); existing != attempts_.end())
    return existing->second.count < limit ? (++existing->second.count, true) : false;
  if (attempts_.size() >= 4096)
    attempts_.erase(std::ranges::min_element(attempts_, {}, [](const auto& entry) { return entry.second.until; }));
  attempts_.emplace(key, Attempts{now + std::chrono::minutes(5), 1});
  return true;
}

void Accounts::clear_attempts(const std::string& key) {
  std::lock_guard lock(attempts_mutex_);
  attempts_.erase(key);
}

void Accounts::credentials(const httplib::Request& request, httplib::Response& response, bool registering) {
  const auto username = lowercase(string_field(request.body, "username"));
  const auto password = string_field(request.body, "password");
  if (username.size() < 3 || !valid_username_chars(username) ||
      password.size() < 12 || password.size() > 128)
    return respond(response, 400, {{"error", "用户名需为 3–32 位字母、数字或下划线，密码需为 12–128 字节"}});

  // Restrict concurrent Argon2 operations to fit the service's memory budget.
  if (!password_slots_.try_acquire())
    return respond(response, 429, {{"error", "登录服务繁忙，请稍后重试"}});
  struct Slot {
    std::counting_semaphore<2>& semaphore;
    ~Slot() { semaphore.release(); }
  } slot{password_slots_};
  const auto ip = client_ip(request);
  if ((!ip.empty() && !allow_attempt("ip:" + ip, 30)) || !allow_attempt(username))
    return respond(response, 429, {{"error", "尝试次数过多，请稍后重试"}});

  const auto token = new_token();
  std::optional<int64_t> id;
  if (registering) {
    const auto hash = password_hash(password);
    pg::conn c(pool_);
    if (const auto row = db::create_account(c, {.username = username, .password_hash = hash})) id = row->id;
    else return respond(response, 409, {{"error", "这个用户名已被注册"}});
  } else {
    const auto row = [&] { pg::conn c(pool_); return db::account_credentials(c, username); }();
    const auto& stored = row ? row->password_hash : dummy_hash_;
    if (crypto_pwhash_str_verify(stored.c_str(), password.data(), password.size()) != 0 || !row)
      return respond(response, 401, {{"error", "用户名或密码有误，或账号已停用"}});
    id = row->id;
  }
  pg::conn c(pool_);
  db::delete_expired(c);
  db::create_session(c, {.token_hash = token_hash(token), .account_id = *id});
  clear_attempts(username);
  session_cookie(response, token);
  respond(response, registering ? 201 : 200, {{"ok", true}});
}

void Accounts::save_binding(const httplib::Request& request, httplib::Response& response,
                            const Account& account, const collector::StudentSession& session) {
  if (request.has_param("up366Uid") && binding_uid(account, request) != session.uid)
    return respond(response, 409, {{"error", "验证的天学网账号与要更新的账号不一致"}});
  const auto owner = binding_owner(account.id, session.uid);
  std::vector<unsigned char> sealed(kNonceSize + session.cookie.size() + kTagSize);
  randombytes_buf(sealed.data(), kNonceSize);
  crypto_aead_xchacha20poly1305_ietf_encrypt(
      sealed.data() + kNonceSize, nullptr, reinterpret_cast<const unsigned char*>(session.cookie.data()),
      session.cookie.size(), reinterpret_cast<const unsigned char*>(owner.data()), owner.size(), nullptr,
      sealed.data(), key_.data());
  pg::conn c(pool_);
  if (!db::upsert_up366_binding(c, {.up366_uid = session.uid, .account_id = account.id,
                                    .up366_cookie = hex(sealed.data(), sealed.size())}))
    return respond(response, 409, {{"error", "该天学网账号已绑定到另一个本站账号"}});
  auto result = profile(account);
  result["boundUp366Uid"] = std::to_string(session.uid);
  respond(response, 200, result);
}

json Accounts::profile(const Account& account) {
  pg::conn c(pool_);
  auto uids = json::array();
  for (const auto& row : db::bound_up366_uids(c, account.id)) uids.push_back(std::to_string(row.up366_uid));
  return {{"id", std::to_string(account.id)}, {"username", account.username},
          {"isAdmin", account.is_admin}, {"up366Uids", std::move(uids)}};
}

int64_t Accounts::binding_uid(const Account& account, const httplib::Request& request) {
  const auto rows = [&] { pg::conn c(pool_); return db::bound_up366_uids(c, account.id); }();
  if (request.has_param("up366Uid")) {
    const auto requested = request.get_param_value("up366Uid");
    for (const auto& row : rows)
      if (std::to_string(row.up366_uid) == requested) return row.up366_uid;
    throw collector::UpstreamError(404, "未找到该天学网账号绑定");
  }
  if (rows.empty()) throw collector::UpstreamError(409, "请先绑定天学网账号");
  if (rows.size() != 1) throw collector::UpstreamError(400, "请选择一个天学网账号");
  return rows.front().up366_uid;
}

collector::StudentSession Accounts::up366_session(const Account& account, int64_t uid) {
  const auto row = [&] { pg::conn c(pool_); return db::bound_cookie(c, {.account_id = account.id, .up366_uid = uid}); }();
  const std::string_view sealed = row ? std::string_view(row->up366_cookie) : std::string_view();
  const auto owner = binding_owner(account.id, uid);
  std::vector<unsigned char> bytes(sealed.size() / 2);
  std::string cookie(std::max(bytes.size(), kNonceSize + kTagSize) - kNonceSize - kTagSize, '\0');
  if (bytes.size() <= kNonceSize + kTagSize || bytes.size() > kNonceSize + kTagSize + kMaxCookieSize ||
      !unhex(sealed, bytes.data(), bytes.size()) ||
      crypto_aead_xchacha20poly1305_ietf_decrypt(
          reinterpret_cast<unsigned char*>(cookie.data()), nullptr, nullptr, bytes.data() + kNonceSize,
          bytes.size() - kNonceSize, reinterpret_cast<const unsigned char*>(owner.data()), owner.size(),
          bytes.data(), key_.data()) != 0)
    throw collector::UpstreamError(424, "无法读取天学网会话，请更新会话");
  return {uid, std::move(cookie)};
}

void Accounts::mount(httplib::Server& server) {
  const auto read = [](auto action) {
    return [action](const httplib::Request& req, httplib::Response& res) { handle(res, [&] { action(req, res); }); };
  };
  const auto write = [](auto action) {
    return [action](const httplib::Request& req, httplib::Response& res) {
      handle(res, [&] {
        if (!account_write_allowed(req)) return respond(res, 403, {{"error", "请求来源无效"}});
        if (req.body.size() > 16 * 1024) return respond(res, 413, {{"error", "请求内容过大"}});
        action(req, res);
      });
    };
  };
  const auto signed_in = [this](auto action) {
    return [this, action](const httplib::Request& req, httplib::Response& res) {
      const auto account = authenticate(req);
      if (!account) return respond(res, 401, {{"error", "请先登录本站账号"}, {"code", "session_required"}});
      action(req, res, *account);
    };
  };
  const auto admin = [signed_in](auto action) {
    return signed_in([action](const httplib::Request& req, httplib::Response& res, const Account& account) {
      if (!account.is_admin) return respond(res, 403, {{"error", "需要管理员权限"}});
      action(req, res, account);
    });
  };

  server.Post("/api/account/register", write([this](const auto& req, auto& res) { credentials(req, res, true); }));
  server.Post("/api/account/login", write([this](const auto& req, auto& res) { credentials(req, res, false); }));
  server.Post("/api/account/logout", write([this](const auto& req, auto& res) {
    if (const auto hash = request_token_hash(req); !hash.empty()) {
      pg::conn c(pool_);
      db::delete_session(c, hash);
    }
    session_cookie(res, "");
    respond(res, 200, {{"ok", true}});
  }));
  server.Get("/api/account", read(signed_in([this](const auto&, auto& res, const Account& account) {
    respond(res, 200, profile(account));
  })));

  server.Post("/api/account/up366/bind", write(signed_in([this](const auto& req, auto& res, const Account& account) {
    const auto username = string_field(req.body, "username");
    const auto password = string_field(req.body, "password");
    if (username.empty() || username.size() > 120 || username.find_first_of(" \t\r\n") != std::string::npos ||
        password.empty() || password.size() > 60)
      return respond(res, 400, {{"error", "请输入天学网账号和密码"}});
    const auto key = "up366:" + lowercase(username);
    if (!allow_attempt(key)) return respond(res, 429, {{"error", "尝试次数过多，请稍后重试"}});
    const auto session = collector::login_student(username, password);
    if (!valid_cookie(session.cookie)) return respond(res, 502, {{"error", "天学网返回的登录会话无效"}});
    clear_attempts(key);
    save_binding(req, res, account, session);
  })));
  server.Post("/api/account/up366", write(signed_in([this](const auto& req, auto& res, const Account& account) {
    const auto cookie = string_field(req.body, "cookie");
    if (!valid_cookie(cookie)) return respond(res, 400, {{"error", "请输入有效的天学网请求 Cookie"}});
    save_binding(req, res, account, {collector::current_student_uid(cookie), cookie});
  })));

  server.Get("/api/admin/users", read(admin([this](const auto& req, auto& res, const Account&) {
    const auto search = lowercase(req.get_param_value("q"));
    const auto offset = parse_id(req.has_param("offset") ? req.get_param_value("offset") : "0");
    if (!valid_username_chars(search) || !offset)
      return respond(res, 400, {{"error", "搜索词或分页参数无效"}});
    constexpr int limit = 20;
    pg::conn c(pool_);
    auto rows = db::list_accounts(c, {.search = search, .limit = limit + 1, .offset = *offset});
    const bool has_more = rows.size() > limit;
    if (has_more) rows.pop_back();
    auto items = json::array();
    for (const auto& row : rows)
      items.push_back({{"id", std::to_string(row.id)}, {"username", row.username}, {"isAdmin", row.is_admin},
                       {"disabled", row.disabled}, {"bindingCount", row.binding_count}});
    respond(res, 200, {{"items", std::move(items)}, {"limit", limit}, {"hasMore", has_more}});
  })));
  // Administrators are trusted: the actions do what they say, with no further checks.
  server.Post(R"(/api/admin/users/(\d+)/action)", write(admin([this](const auto& req, auto& res, const Account& account) {
    const auto id = parse_id(req.matches[1].str());
    const auto action = string_field(req.body, "action");
    if (!id) return respond(res, 400, {{"error", "用户 ID 无效"}});
    if (*id == account.id) return respond(res, 409, {{"error", "不能通过管理页操作当前账号"}});
    pg::conn c(pool_);
    if (action == "grant-admin" || action == "revoke-admin") db::set_admin(c, {.is_admin = action == "grant-admin", .id = *id});
    else if (action == "disable" || action == "enable") db::set_disabled(c, {.disabled = action == "disable", .id = *id});
    else if (action != "revoke-sessions") return respond(res, 400, {{"error", "操作无效"}});
    if (action == "disable" || action == "revoke-sessions") db::delete_account_sessions(c, *id);
    respond(res, 200, {{"ok", true}});
  })));
}

} // namespace up366
