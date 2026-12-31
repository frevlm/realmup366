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
// 错题本: lists the wrong choice and fill-in questions with their standard answers, and hands in
// the standard answers of `count` of them, or of the one `question_id` names.
nlohmann::json list_wrong_questions(const StudentSession& session);
nlohmann::json correct_wrong_questions(const StudentSession& session, int count, const std::string& question_id = {});

} // namespace up366::collector
