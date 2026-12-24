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

nlohmann::json list_courses(const std::string& session_file);
nlohmann::json list_assignments(const std::string& session_file, int64_t course_id, int limit, int offset);
nlohmann::json fetch_assignment(const std::string& session_file, int64_t course_id, const std::string& task_id);

} // namespace up366::collector
