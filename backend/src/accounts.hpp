#pragma once

#include <array>
#include <chrono>
#include <mutex>
#include <unordered_map>

#include <pg/pg.hpp>
#include <sodium.h>

#include "httplib.h"
#include "json.hpp"
#include "upstream.hpp"

namespace up366 {

using json = nlohmann::json;

struct Account {
  int64_t id;
  std::string username;
  bool is_admin;
};

// Where realtudy is: site for the browser, url for this server, key for realtudy's realmup366 routes.
struct Realtudy {
  std::string site;
  std::string url;
  std::string key;
};

// Site accounts (from realtudy), their sessions and their UP366 bindings.
class Accounts {
public:
  Accounts(pg::pool& pool, const std::string& cookie_key, Realtudy realtudy);
  void mount(httplib::Server& server);
  std::optional<Account> authenticate(const httplib::Request& request);
  // The UID of the binding the request picks: its up366Uid, or the only one.
  int64_t binding_uid(const Account& account, const httplib::Request& request);
  collector::StudentSession up366_session(const Account& account, int64_t uid);

private:
  void realtudy_callback(const httplib::Request& request, httplib::Response& response);
  void save_binding(const httplib::Request& request, httplib::Response& response,
                    const Account& account, const collector::StudentSession& session);
  json profile(const Account& account);
  bool allow_attempt(const std::string& key, int limit = 10);
  void clear_attempts(const std::string& key);

  struct Attempts {
    std::chrono::steady_clock::time_point until;
    int count = 0;
  };

  pg::pool& pool_;
  std::array<unsigned char, crypto_aead_xchacha20poly1305_ietf_KEYBYTES> key_{};
  Realtudy realtudy_;
  std::mutex attempts_mutex_;
  std::unordered_map<std::string, Attempts> attempts_;
};

bool account_write_allowed(const httplib::Request& request);

} // namespace up366
