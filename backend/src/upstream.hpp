#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>

#include "json.hpp"

namespace up366::collector {

class UpstreamError : public std::runtime_error {
public:
  UpstreamError(int status, const std::string& message) : std::runtime_error(message), status(status) {}
  const int status;
};

struct StudentSession {
  int64_t uid;
  std::string cookie;
};

struct DesktopEndpoints {
  std::string sso_origin = "https://sso.up366.cn";
  std::string user_origin = "https://user-api.up366.cn";
};

int64_t current_student_uid(const std::string& cookie);
StudentSession login_student(const std::string& username, const std::string& password,
                             const DesktopEndpoints& endpoints = {});
nlohmann::json list_courses(const StudentSession& session);
nlohmann::json list_assignments(const StudentSession& session, int64_t course_id, int limit, int offset);
nlohmann::json fetch_assignment(const StudentSession& session, int64_t course_id, const std::string& task_id);
// 错题订正: draws up to `count` wrong questions (null when none are left), then submits
// the student's own answers ({questionId: [answer per blank]}) for that batch.
nlohmann::json draw_correction(const StudentSession& session, int count);
nlohmann::json submit_correction(const StudentSession& session, const nlohmann::json& drawn,
                                 const nlohmann::json& answers, int64_t seconds);

} // namespace up366::collector
