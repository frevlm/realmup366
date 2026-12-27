#pragma once

#include <array>
#include <chrono>
#include <mutex>
#include <semaphore>
#include <string_view>
#include <unordered_map>

#include <sodium.h>

#include "db.hpp"
#include "httplib.h"
#include "upstream.hpp"

namespace up366 {

// Where realtudy is: site for the browser, url for this server, key for realtudy's realmup366 routes.
struct Realtudy {
  std::string site;
  std::string url;
  std::string key;
};

class Accounts {
public:
  Accounts(Database& db, const std::string& cookie_key, Realtudy realtudy);
  void mount(httplib::Server& server);
  std::optional<Account> authenticate(const httplib::Request& request);
  int64_t binding_uid(const Account& account, const httplib::Request& request);
  collector::StudentSession upstream_session(const Account& account, int64_t uid);

private:
  void realtudy_callback(const httplib::Request& request, httplib::Response& response);
  void bind_native(const httplib::Request& request, httplib::Response& response, const Account& account);
  void save_binding(const httplib::Request& request, httplib::Response& response,
                    const Account& account, const collector::StudentSession& session);
  json profile(const Account& account);
  bool allow_attempt(const std::string& key, int limit = 10);
  void clear_attempts(const std::string& key);
  std::string encrypt_cookie(int64_t account_id, int64_t uid, const std::string& cookie) const;

  struct Attempts {
    std::chrono::steady_clock::time_point until;
    int count = 0;
  };

  Database& db_;
  std::array<unsigned char, crypto_aead_xchacha20poly1305_ietf_KEYBYTES> key_{};
  Realtudy realtudy_;
  std::counting_semaphore<4> native_slots_{4};
  std::mutex attempts_mutex_;
  std::unordered_map<std::string, Attempts> attempts_;
};

bool account_write_allowed(const httplib::Request& request);

} // namespace up366
