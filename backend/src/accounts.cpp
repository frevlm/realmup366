#include "accounts.hpp"

#include <algorithm>
#include <charconv>
#include <vector>

namespace up366 {
namespace {

constexpr std::string_view kCookieName = "__Host-up366_session";
constexpr size_t kTokenSize = 32;
constexpr size_t kMaxCookieSize = 8192;
constexpr size_t kNonceSize = crypto_aead_xchacha20poly1305_ietf_NPUBBYTES;
constexpr size_t kTagSize = crypto_aead_xchacha20poly1305_ietf_ABYTES;
constexpr std::string_view kBindingCookieVersion = "v2:";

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
    const auto start = part.find_first_not_of(" \t");
    if (start != std::string_view::npos) {
      part.remove_prefix(start);
      const auto equal = part.find('=');
      if (equal != std::string_view::npos && part.substr(0, equal) == kCookieName)
        return token_hash(part.substr(equal + 1));
    }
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

std::string string_field(const json& body, const char* name) {
  const auto it = body.find(name);
  return it != body.end() && it->is_string() ? it->get<std::string>() : "";
}

std::string normalized_username(std::string username) {
  for (char& c : username)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return username;
}

bool valid_username_chars(std::string_view username) {
  return username.size() <= 32 &&
      username.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") == std::string_view::npos;
}

template <class Int>
std::optional<Int> parse_nonnegative(std::string_view text) {
  Int value{};
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc{} || end != text.data() + text.size() || value < 0) return std::nullopt;
  return value;
}

std::optional<AccountAction> parse_account_action(std::string_view action) {
  if (action == "grant-admin") return AccountAction::grant_admin;
  if (action == "revoke-admin") return AccountAction::revoke_admin;
  if (action == "disable") return AccountAction::disable;
  if (action == "enable") return AccountAction::enable;
  if (action == "revoke-sessions") return AccountAction::revoke_sessions;
  return std::nullopt;
}

bool require_admin(const std::optional<Account>& account, httplib::Response& response) {
  if (!account)
    respond(response, 401, {{"error", "请先登录本站账号"}, {"code", "session_required"}});
  else if (!account->is_admin)
    respond(response, 403, {{"error", "需要管理员权限"}});
  else
    return true;
  return false;
}

bool valid_cookie(const std::string& cookie) {
  return !cookie.empty() && cookie.size() <= kMaxCookieSize && cookie.find('=') != std::string::npos &&
      std::all_of(cookie.begin(), cookie.end(), [](unsigned char c) { return c >= 0x20 && c < 0x7f; });
}

std::string binding_owner(int64_t account_id, int64_t uid) {
  return std::to_string(account_id) + ":" + std::to_string(uid);
}

std::string client_ip(const httplib::Request& request) {
  std::string_view ip = request.get_header_value("X-Real-IP");
  const auto start = ip.find_first_not_of(" \t");
  if (start == std::string_view::npos) return {};
  ip.remove_prefix(start);
  const auto end = ip.find_last_not_of(" \t");
  if (end != std::string_view::npos) ip = ip.substr(0, end + 1);
  if (ip.empty() || ip.size() > 64) return {};
  if (ip.find_first_not_of("0123456789abcdefABCDEF.:") != std::string_view::npos) return {};
  return std::string(ip);
}

template <class F>
void handle(httplib::Response& response, F&& fn) {
  response.set_header("Cache-Control", "no-store");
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

Accounts::Accounts(Database& db, const std::string& cookie_key) : db_(db) {
  if (sodium_init() < 0) throw std::runtime_error("libsodium initialization failed");
  if (!unhex(cookie_key, key_.data(), key_.size()))
    throw std::invalid_argument("UP366_COOKIE_KEY must be 64 hexadecimal characters");
  dummy_hash_ = password_hash(new_token());
}

std::optional<Account> Accounts::authenticate(const httplib::Request& request) {
  const auto hash = request_token_hash(request);
  return hash.empty() ? std::nullopt : db_.session_account(hash);
}

bool Accounts::allow_attempt(const std::string& key, int limit) {
  std::lock_guard lock(attempts_mutex_);
  const auto now = std::chrono::steady_clock::now();
  std::erase_if(attempts_, [now](const auto& entry) { return entry.second.until <= now; });
  auto existing = attempts_.find(key);
  if (existing == attempts_.end()) {
    if (attempts_.size() >= 4096) {
      auto victim = std::min_element(
          attempts_.begin(), attempts_.end(),
          [](const auto& a, const auto& b) {
            return a.second.until != b.second.until
                ? a.second.until < b.second.until
                : a.second.count < b.second.count;
          });
      if (victim != attempts_.end()) attempts_.erase(victim);
    }
    attempts_.emplace(key, Attempts{now + std::chrono::minutes(5), 1});
    return true;
  }
  if (existing->second.count >= limit) return false;
  ++existing->second.count;
  return true;
}

void Accounts::clear_attempts(const std::string& key) {
  std::lock_guard lock(attempts_mutex_);
  attempts_.erase(key);
}

void Accounts::credentials(const httplib::Request& request, httplib::Response& response, bool registering) {
  const auto body = json::parse(request.body, nullptr, false);
  const auto username = normalized_username(string_field(body, "username"));
  const auto password = string_field(body, "password");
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
  if (!ip.empty() && !allow_attempt("ip:" + ip, 30))
    return respond(response, 429, {{"error", "尝试次数过多，请稍后重试"}});
  if (!allow_attempt(username, 10))
    return respond(response, 429, {{"error", "尝试次数过多，请稍后重试"}});

  auto token = new_token();
  const auto hash = token_hash(token);
  if (registering) {
    if (!db_.create_account(username, password_hash(password), hash))
      return respond(response, 409, {{"error", "这个用户名已被注册"}});
  } else {
    const auto credentials = db_.account_credentials(username);
    const auto& stored = credentials ? credentials->password_hash : dummy_hash_;
    const bool valid = crypto_pwhash_str_verify(stored.c_str(), password.data(), password.size()) == 0;
    if (!credentials || !valid || !db_.create_session(credentials->id, hash))
      return respond(response, 401, {{"error", "用户名或密码有误，或账号已停用"}});
  }
  clear_attempts(username);
  session_cookie(response, token);
  respond(response, registering ? 201 : 200, {{"ok", true}});
}

void Accounts::bind_native(const httplib::Request& request, httplib::Response& response, const Account& account) {
  const auto body = json::parse(request.body, nullptr, false);
  const auto username = string_field(body, "username");
  const auto password = string_field(body, "password");
  if (username.empty() || username.size() > 120 || username.find_first_of(" \t\r\n") != std::string::npos ||
      password.empty() || password.size() > 60)
    return respond(response, 400, {{"error", "请输入天学网账号和密码"}});

  if (!native_slots_.try_acquire()) return respond(response, 429, {{"error", "登录服务繁忙，请稍后重试"}});
  struct Slot {
    std::counting_semaphore<4>& semaphore;
    ~Slot() { semaphore.release(); }
  } slot{native_slots_};
  auto key = "up366:" + username;
  for (char& c : key)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  if (!allow_attempt(key)) return respond(response, 429, {{"error", "尝试次数过多，请稍后重试"}});

  const auto session = collector::login_student(username, password);
  if (!valid_cookie(session.cookie)) return respond(response, 502, {{"error", "天学网返回的登录会话无效"}});
  clear_attempts(key);
  save_binding(request, response, account, session);
}

void Accounts::save_binding(const httplib::Request& request, httplib::Response& response,
                            const Account& account, const collector::StudentSession& session) {
  if (request.has_param("up366Uid") && binding_uid(account, request) != session.uid)
    return respond(response, 409, {{"error", "验证的天学网账号与要更新的账号不一致"}});
  if (!db_.upsert_up366_binding(account.id, session.uid, encrypt_cookie(account.id, session.uid, session.cookie)))
    return respond(response, 409, {{"error", "该天学网账号已绑定到另一个本站账号"}});
  auto result = profile(account);
  result["boundUp366Uid"] = std::to_string(session.uid);
  respond(response, 200, result);
}

json Accounts::profile(const Account& account) {
  auto uids = json::array();
  for (const auto uid : db_.bound_up366_uids(account.id)) uids.push_back(std::to_string(uid));
  return {{"id", std::to_string(account.id)}, {"username", account.username},
          {"isAdmin", account.is_admin}, {"up366Uids", std::move(uids)}};
}

int64_t Accounts::binding_uid(const Account& account, const httplib::Request& request) {
  const auto uids = db_.bound_up366_uids(account.id);
  if (request.has_param("up366Uid")) {
    const auto requested = request.get_param_value("up366Uid");
    for (const auto uid : uids)
      if (std::to_string(uid) == requested) return uid;
    throw collector::UpstreamError(404, "未找到该天学网账号绑定");
  }
  if (uids.empty()) throw collector::UpstreamError(409, "请先绑定天学网账号");
  if (uids.size() != 1) throw collector::UpstreamError(400, "请选择一个天学网账号");
  return uids.front();
}

std::string Accounts::encrypt_cookie(int64_t account_id, int64_t uid, const std::string& cookie) const {
  const auto owner = binding_owner(account_id, uid);
  std::vector<unsigned char> encrypted(kNonceSize + cookie.size() + kTagSize);
  randombytes_buf(encrypted.data(), kNonceSize);
  crypto_aead_xchacha20poly1305_ietf_encrypt(
      encrypted.data() + kNonceSize, nullptr, reinterpret_cast<const unsigned char*>(cookie.data()), cookie.size(),
      reinterpret_cast<const unsigned char*>(owner.data()), owner.size(), nullptr, encrypted.data(), key_.data());
  return std::string(kBindingCookieVersion) + hex(encrypted.data(), encrypted.size());
}

collector::StudentSession Accounts::upstream_session(const Account& account, int64_t uid) {
  const auto stored = db_.bound_cookie(account.id, uid);
  if (!stored) throw collector::UpstreamError(404, "未找到该天学网账号绑定");
  std::string_view ciphertext = *stored;
  const bool per_binding = ciphertext.starts_with(kBindingCookieVersion);
  if (per_binding) ciphertext.remove_prefix(kBindingCookieVersion.size());
  if (ciphertext.size() % 2 || ciphertext.size() <= (kNonceSize + kTagSize) * 2 ||
      ciphertext.size() > (kNonceSize + kTagSize + kMaxCookieSize) * 2)
    throw collector::UpstreamError(424, "无法读取天学网会话，请更新会话");
  // The original single binding used only the project account ID.
  const auto owner = per_binding ? binding_owner(account.id, uid) : std::to_string(account.id);
  std::vector<unsigned char> encrypted(ciphertext.size() / 2);
  std::string cookie(encrypted.size() - kNonceSize - kTagSize, '\0');
  if (!unhex(ciphertext, encrypted.data(), encrypted.size()) ||
      crypto_aead_xchacha20poly1305_ietf_decrypt(
          reinterpret_cast<unsigned char*>(cookie.data()), nullptr, nullptr,
          encrypted.data() + kNonceSize, encrypted.size() - kNonceSize,
          reinterpret_cast<const unsigned char*>(owner.data()), owner.size(), encrypted.data(), key_.data()) != 0)
    throw collector::UpstreamError(424, "无法读取天学网会话，请更新会话");
  return {uid, std::move(cookie)};
}

void Accounts::mount(httplib::Server& server) {
  const auto write = [](auto action) {
    return [action](const httplib::Request& req, httplib::Response& res) {
      handle(res, [&] {
        if (!account_write_allowed(req)) return respond(res, 403, {{"error", "请求来源无效"}});
        if (req.body.size() > 16 * 1024) return respond(res, 413, {{"error", "请求内容过大"}});
        action(req, res);
      });
    };
  };
  server.Post("/api/account/register", write([this](const auto& req, auto& res) { credentials(req, res, true); }));
  server.Post("/api/account/login", write([this](const auto& req, auto& res) { credentials(req, res, false); }));
  server.Post("/api/account/up366/bind", write([this](const auto& req, auto& res) {
    const auto account = authenticate(req);
    if (!account) return respond(res, 401, {{"error", "请先登录本站账号"}, {"code", "session_required"}});
    bind_native(req, res, *account);
  }));
  server.Post("/api/account/logout", write([this](const auto& req, auto& res) {
    if (const auto hash = request_token_hash(req); !hash.empty()) db_.delete_session(hash);
    session_cookie(res, "");
    respond(res, 200, {{"ok", true}});
  }));
  server.Get("/api/account", [this](const auto& req, auto& res) {
    handle(res, [&] {
      const auto account = authenticate(req);
      if (!account) return respond(res, 401, {{"error", "请先登录"}, {"code", "session_required"}});
      respond(res, 200, profile(*account));
    });
  });
  server.Post("/api/account/up366", write([this](const auto& req, auto& res) {
    const auto account = authenticate(req);
    if (!account) return respond(res, 401, {{"error", "请先登录本站账号"}, {"code", "session_required"}});
    const auto cookie = string_field(json::parse(req.body, nullptr, false), "cookie");
    if (!valid_cookie(cookie)) return respond(res, 400, {{"error", "请输入有效的天学网请求 Cookie"}});
    const auto uid = collector::current_student_uid(cookie);
    save_binding(req, res, *account, {uid, cookie});
  }));
  server.Get("/api/admin/users", [this](const auto& req, auto& res) {
    handle(res, [&] {
      if (!require_admin(authenticate(req), res)) return;
      const auto search = normalized_username(req.get_param_value("q"));
      const auto offset = req.has_param("offset")
          ? parse_nonnegative<int>(req.get_param_value("offset")) : std::optional<int>(0);
      if (!valid_username_chars(search) || !offset)
        return respond(res, 400, {{"error", "搜索词或分页参数无效"}});
      respond(res, 200, db_.list_accounts(search, *offset));
    });
  });
  server.Post(R"(/api/admin/users/(\d+)/action)", write([this](const auto& req, auto& res) {
    const auto account = authenticate(req);
    if (!require_admin(account, res)) return;
    const auto target_id = parse_nonnegative<int64_t>(req.matches[1].str());
    const auto action = parse_account_action(string_field(json::parse(req.body, nullptr, false), "action"));
    if (!target_id || *target_id == 0 || !action)
      return respond(res, 400, {{"error", "用户 ID 或操作无效"}});
    if (account->id == *target_id)
      return respond(res, 409, {{"error", "不能通过管理页操作当前账号"}});

    switch (db_.change_account(account->id, request_token_hash(req), *target_id, *action)) {
      case AccountChange::not_found:
        return respond(res, 404, {{"error", "用户不存在"}});
      case AccountChange::forbidden:
        return respond(res, 403, {{"error", "管理员权限已失效，请刷新页面"}});
      case AccountChange::conflict:
        return respond(res, 409, {{"error", "请先启用该账号或撤销其管理员权限，再进行此操作"}});
      case AccountChange::ok:
        return respond(res, 200, {{"ok", true}});
    }
  }));
}

} // namespace up366
