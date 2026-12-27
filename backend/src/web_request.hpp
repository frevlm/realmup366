#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <curl/curl.h>

namespace up366::collector {

inline constexpr auto kStudentOrigin = "https://student.up366.cn";
inline constexpr auto kReportOrigin = "https://report1.up366.cn";
inline constexpr auto kSsoOrigin = "https://sso.up366.cn";
inline constexpr auto kDesktopUserAgent = "PC-Up366-Student 6.14.3";
inline constexpr auto kPasswordSalt = "fa&s*l%$k!fq$k!ld@fjlk";
inline constexpr auto kLoginUtKeyword = "loginEncryptionParameter";

enum class FormContext { StudentWeb, StudentDesktop, ReportWeb };

struct DesktopAuth {
  std::string client_id;
  std::string tgt;
};

inline void configure_student_desktop_transport(CURL* curl) {
  curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
  const auto features = curl_version_info(CURLVERSION_NOW)->features;
  if ((features & CURL_VERSION_LIBZ) && (features & CURL_VERSION_BROTLI)) {
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "gzip, deflate, br");
  }
}

inline std::vector<std::string> native_login_headers(std::string_view client_id,
                                                     std::string_view request_id,
                                                     std::string_view tgt = {}) {
  // Matches the Windows 6.14.3 client's native POST /v2/tickets-v3 headers.
  return {
      "Connection: keep-alive",
      "Authorization;",
      "Cache-Control: no-cache",
      "Content-Type: application/x-www-form-urlencoded",
      "X-App-Name: student-pc",
      "clientId: " + std::string(client_id),
      "u3r: " + std::string(request_id),
      tgt.empty() ? "u3t;" : "u3t: " + std::string(tgt),
      std::string("user-agent: ") + kDesktopUserAgent,
      "x-requested-with: PC",
      "Sec-Fetch-Site: none",
      "Sec-Fetch-Mode: no-cors",
      "Sec-Fetch-Dest: empty",
      "Accept-Language: en-US",
  };
}

inline std::vector<std::string> form_headers(std::string_view url, FormContext context,
                                             const DesktopAuth* auth = nullptr,
                                             std::string_view request_id = {}) {
  if (context == FormContext::StudentDesktop) {
    // These student APIs run in the desktop client's embedded page.
    std::vector<std::string> headers = {
        "Content-Type: application/x-www-form-urlencoded; charset=UTF-8",
        "X-Requested-With: XMLHttpRequest",
        "Accept: */*",
        "Accept-Language: en-US",
        "Connection: keep-alive",
        std::string("Referer: ") + kStudentOrigin + "/",
        "Sec-Fetch-Dest: empty",
        "Sec-Fetch-Mode: cors",
        "Sec-Fetch-Site: same-site",
        std::string("User-Agent: ") + kDesktopUserAgent,
        "sec-ch-ua: \"Not?A_Brand\";v=\"8\", \"Chromium\";v=\"108\"",
        "sec-ch-ua-mobile: ?0",
        "sec-ch-ua-platform: \"Windows\"",
    };
    if (auth) {
      headers.emplace_back("Authorization;");
      headers.emplace_back("X-App-Name: student-pc");
      headers.push_back("clientId: " + auth->client_id);
      if (!request_id.empty()) headers.push_back("u3r: " + std::string(request_id));
      headers.push_back(auth->tgt.empty() ? "u3t;" : "u3t: " + auth->tgt);
    }
    return headers;
  }

  const bool student_web = context == FormContext::StudentWeb;
  const std::string origin = student_web ? kStudentOrigin : kReportOrigin;
  std::vector<std::string> headers = {
      student_web ? "Content-Type: application/x-www-form-urlencoded; charset=utf-8"
                  : "Content-Type: application/x-www-form-urlencoded; charset=UTF-8",
      "X-Requested-With: XMLHttpRequest",
      student_web ? "Accept: */*" : "Accept: application/json, text/plain, */*",
      "Origin: " + origin,
      "Referer: " + origin + "/",
  };
  if (student_web && (url.starts_with("https://sso.up366.cn/") ||
                      url.starts_with("https://user-api.up366.cn/"))) {
    headers.emplace_back("Custom-Agent: student-web-6.12.1");
  }
  return headers;
}

template <class Md5Fn>
std::string desktop_login_password_hash(std::string_view password, Md5Fn&& md5_hex) {
  return md5_hex(md5_hex(std::string(password)) + kPasswordSalt);
}

template <class Md5Fn>
std::string desktop_login_ut(std::string_view username, std::string_view password_hash,
                             uint64_t timestamp_ms, Md5Fn&& md5_hex) {
  const std::string ts = md5_hex(std::to_string(timestamp_ms));
  std::string material;
  material.reserve(username.size() + password_hash.size() + std::char_traits<char>::length(kLoginUtKeyword) +
                   ts.size());
  material.append(username);
  material.append(password_hash);
  material.append(kLoginUtKeyword);
  material.append(ts);
  return ts.substr(0, 10) + md5_hex(material) + ts.substr(10);
}

} // namespace up366::collector
