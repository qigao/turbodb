#ifndef ORM_TEST_CPP_PLUGIN_ROW_HPP
#define ORM_TEST_CPP_PLUGIN_ROW_HPP

#include <orm.hpp>
#include <cstdlib>

namespace test_plugin {
inline orm::config memory_database() {
  return orm::config("sqlite").option("filename", ":memory:");
}

inline orm::config schema_database() {
  const char *path = std::getenv("ORM_SCHEMA_DB");
  if (!path || !*path) throw std::runtime_error("missing ORM_SCHEMA_DB");
  return orm::config("sqlite").option("filename", path);
}

inline void execute(orm::publisher<orm_command_result_t> command) {
  orm_command_result_t result = ORM_COMMAND_RESULT_INIT;
  const auto step = command.next(result);
  if (step.kind == CFLOW_STEP_ERROR) throw orm::flow_error(step.error);
  if (step.kind != CFLOW_STEP_VALUE_AND_DONE) throw orm::flow_error("missing command result");
}

inline orm::runtime sqlite_runtime() {
  const char *path = std::getenv("ORM_SQLITE_PLUGIN");
  if (path == nullptr) throw std::runtime_error("missing ORM_SQLITE_PLUGIN");
  orm::runtime owner;
  owner.load_driver("sqlite", path);
  return owner;
}
} // namespace test_plugin

struct plugin_row { int id; long score; };
cmeta_reflect_value(plugin_row, "orm.test.PluginCppRow",
    cmeta_field(int, id)
    cmeta_field(long, score)
);
ORM_DECLARE_ROW(plugin_row);

template <> inline constexpr auto orm::model<plugin_row> = orm::table("people",
    orm::key("id", "person_id"), orm::column("score", "points"));

#endif
