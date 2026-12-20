#ifndef ORM_TEST_CPP_SCHEDULER_HPP
#define ORM_TEST_CPP_SCHEDULER_HPP

#include <orm.hpp>
#include <threads/threads.h>

namespace test_plugin {
struct flow_scheduler {
  cflow_scheduler native{};
  flow_scheduler() {
    if (!cflow_scheduler_test_init(&native)) throw std::runtime_error("scheduler init");
  }
  flow_scheduler(const flow_scheduler &) = delete;
  flow_scheduler &operator=(const flow_scheduler &) = delete;
  ~flow_scheduler() { cflow_scheduler_destroy(&native); }
  void drain() { (void)cflow_scheduler_run_until_idle(&native, 0u); }
};

template <typename Stop>
void pump_until(cflow_scheduler &scheduler, Stop stop) {
  constexpr int max_pumps = 5000;
  for (int attempt = 0; attempt < max_pumps && !stop(); ++attempt) {
    (void)cflow_scheduler_advance(&scheduler, 1u);
    sleep_ms(1u);
  }
}
} // namespace test_plugin
#endif
