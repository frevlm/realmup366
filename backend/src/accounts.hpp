#pragma once

#include <array>
#include <chrono>
#include <mutex>
#include <string_view>
#include <unordered_map>

#include <sodium.h>

#include "db.hpp"
#include "httplib.h"
#include "upstream.hpp"

namespace up366 {

class Accounts {
public:
  Accounts(Database& db, const std::string& cookie_key);
  void mount(httplib::Server& server);
  std::optional<Account> authenticate(const httplib::Request& request);
  collector::StudentSession upstream_session(const Account& account);

private:
  void credentials(const httplib::Request& request, httplib::Response& response, bool registering);
  std::string encrypt_cookie(int64_t account_id, const std::string& cookie) const;

  struct Attempts {
    std::chrono::steady_clock::time_point until;
    int count = 0;
  };

  Database& db_;
  std::array<unsigned char, crypto_aead_xchacha20poly1305_ietf_KEYBYTES> key_{};
  std::string dummy_hash_;
  std::mutex password_mutex_;
  std::unordered_map<std::string, Attempts> attempts_;
};

bool account_write_allowed(const httplib::Request& request);

} // namespace up366
