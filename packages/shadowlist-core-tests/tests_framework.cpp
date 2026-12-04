/*
 * Tests of the checks in TestFramework.hpp.
 */

#include "TestFramework.hpp"

#include <limits>

using namespace slt;

namespace {

/*
 * Whether check fails its test.
 */
template <typename Check>
bool fails(const Check& check) {
  try {
    check();
  } catch (const AssertionError&) {
    return true;
  }
  return false;
}

}

TEST(check_near_fails_on_a_value_that_is_not_a_number) {
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const double infinity = std::numeric_limits<double>::infinity();
  CHECK(fails([&] { CHECK_NEAR(nan, 1.0, 0.5); }));
  CHECK(fails([&] { CHECK_NEAR(1.0, nan, 0.5); }));
  CHECK(fails([&] { CHECK_NEAR(nan, nan, 0.5); }));
  CHECK(fails([&] { CHECK_NEAR(infinity, infinity, 0.5); }));
  CHECK(fails([&] { CHECK_NEAR(1.0, 2.0, 0.5); }));
  CHECK(!fails([&] { CHECK_NEAR(1.0, 1.25, 0.5); }));
}
