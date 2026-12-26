#pragma once

#include <string>
#include <string_view>
#include <vector>

#include <curl/curl.h>

namespace up366::collector {

inline constexpr auto kStudentOrigin = "https://student.up366.cn";
inline constexpr auto kReportOrigin = "https://report1.up366.cn";

enum class FormContext { StudentWeb, StudentDesktop, ReportWeb };

inline void configure_student_desktop_transport(CURL* curl) {
  curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
  const auto features = curl_version_info(CURLVERSION_NOW)->features;
  if ((features & CURL_VERSION_LIBZ) && (features & CURL_VERSION_BROTLI))
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "gzip, deflate, br");
}

inline std::vector<std::string> form_headers(std::string_view url, FormContext context) {
  if (context == FormContext::StudentDesktop) {
    // These student APIs run in the desktop client's embedded page.
    return {
        "Content-Type: application/x-www-form-urlencoded; charset=UTF-8",
        "X-Requested-With: XMLHttpRequest",
        "Accept: */*",
        "Accept-Language: en-US",
        "Connection: keep-alive",
        std::string("Referer: ") + kStudentOrigin + "/",
        "Sec-Fetch-Dest: empty",
        "Sec-Fetch-Mode: cors",
        "Sec-Fetch-Site: same-site",
        "User-Agent: PC-Up366-Student 6.14.3",
        "sec-ch-ua: \"Not?A_Brand\";v=\"8\", \"Chromium\";v=\"108\"",
        "sec-ch-ua-mobile: ?0",
        "sec-ch-ua-platform: \"Windows\"",
    };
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

} // namespace up366::collector
