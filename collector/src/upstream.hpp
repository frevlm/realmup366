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

int64_t current_student_uid(const std::string& cookie);
StudentSession login_student(const std::string& username, const std::string& password,
                             const std::string& captcha_token);
nlohmann::json list_courses(const StudentSession& session);
nlohmann::json list_assignments(const StudentSession& session, int64_t course_id, int limit, int offset);
nlohmann::json fetch_assignment(const StudentSession& session, int64_t course_id, const std::string& task_id);

} // namespace up366::collector
