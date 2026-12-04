/*
 * Where scroll commands aim before the core lands them, and the anchor a saved position keeps.
 * The Fabric lists and the native lists share both.
 */

#include "TestFramework.hpp"
#include "TestHelpers.hpp"

#include <shadowlist-core/host/ListLayout.hpp>
#include <shadowlist-core/host/ScrollTarget.hpp>

#include <limits>
#include <vector>

using namespace slt;
using namespace azimgd::shadowlist;

namespace {

constexpr double ROW_HEIGHT = 100.0;

/*
 * A container with count measured rows of ROW_HEIGHT at offset.
 */
void layOut(Container& core, std::size_t count, double offset) {
  auto keys = keysFor(count);
  Virtualizer::update(core, inputFor(keys, 0.0));
  std::vector<MeasuredRow> rows;
  for (std::size_t index = 0; index < count; ++index) {
    rows.push_back({index, WINDOW_WIDTH, ROW_HEIGHT, index + 1});
  }
  std::vector<std::uint64_t> firstMeasured;
  applyMeasuredRows(core, rows, false, firstMeasured);
  Virtualizer::update(core, inputFor(keys, offset));
}

}

TEST(command_target_places_the_row_at_its_view_position) {
  Container core;
  layOut(core, 100, 0.0);
  auto start = commandTargetOffset(core, 30, 0.0, 0.0);
  CHECK(start.has_value());
  CHECK_NEAR(*start, 3000.0, 0.01);
  auto centred = commandTargetOffset(core, 30, 0.5, 0.0);
  CHECK_NEAR(*centred, 3000.0 - (WINDOW_HEIGHT - ROW_HEIGHT) * 0.5, 0.01);
  auto moved = commandTargetOffset(core, 30, 0.0, -24.0);
  CHECK_NEAR(*moved, 2976.0, 0.01);
}

TEST(command_target_stays_inside_the_scroll_range) {
  Container core;
  layOut(core, 100, 0.0);
  double maxOffset = 100 * ROW_HEIGHT - WINDOW_HEIGHT;
  CHECK_NEAR(*commandTargetOffset(core, 99, 0.0, 0.0), maxOffset, 0.01);
  CHECK_NEAR(*commandTargetOffset(core, 0, 0.0, -50.0), 0.0, 0.01);
  CHECK_NEAR(*commandTargetOffset(core, SCROLL_TO_END_INDEX, 0.0, 0.0), maxOffset, 0.01);
  CHECK_NEAR(*commandTargetOffset(core, SCROLL_TO_OFFSET_INDEX, 0.0, 1234.0), 1234.0, 0.01);
  CHECK_NEAR(*commandTargetOffset(core, SCROLL_TO_OFFSET_INDEX, 0.0, 1.0e9), maxOffset, 0.01);
  CHECK_NEAR(*commandTargetOffset(core, SCROLL_TO_OFFSET_INDEX, 0.0, -10.0), 0.0, 0.01);
  CHECK(!commandTargetOffset(core, 100, 0.0, 0.0).has_value());
  CHECK(!commandTargetOffset(core, UNDEFINED_INDEX, 0.0, 0.0).has_value());
}

namespace {

std::vector<std::size_t> rowsFrom(std::size_t low, std::size_t high) {
  std::vector<std::size_t> rows;
  for (std::size_t index = low; index <= high; ++index) {
    rows.push_back(index);
  }
  return rows;
}

}

TEST(a_far_animated_command_starts_within_a_window_of_its_target) {
  Container core;
  layOut(core, 100, 0.0);
  // The rows on screen and the rows mounted for the command, up to row 40 on the way in.
  std::vector<std::size_t> mounted = rowsFrom(0, 10);
  for (std::size_t index : rowsFrom(40, 70)) {
    mounted.push_back(index);
  }
  auto forward = commandApproachOffset(core, 0.0, 5000.0, mounted);
  CHECK(forward.has_value());
  CHECK_NEAR(*forward, 5000.0 - WINDOW_HEIGHT, 0.01);
  // Coming from below, the window before the landing lies past the target.
  auto backward = commandApproachOffset(core, 9000.0, 4200.0, rowsFrom(40, 70));
  CHECK(backward.has_value());
  CHECK_NEAR(*backward, 4200.0 + WINDOW_HEIGHT, 0.01);
}

TEST(a_far_animated_command_starts_no_further_than_its_mounted_rows) {
  Container core;
  layOut(core, 100, 0.0);
  auto forward = commandApproachOffset(core, 0.0, 5000.0, rowsFrom(46, 70));
  CHECK(forward.has_value());
  CHECK_NEAR(*forward, 4600.0, 0.01);
  auto backward = commandApproachOffset(core, 9000.0, 3000.0, rowsFrom(26, 41));
  CHECK(backward.has_value());
  CHECK_NEAR(*backward, 4200.0 - WINDOW_HEIGHT, 0.01);
  // The content past the last row is the end of the list, not rows still to mount.
  double maxOffset = 100 * ROW_HEIGHT - WINDOW_HEIGHT;
  auto end = commandApproachOffset(core, 0.0, maxOffset, rowsFrom(85, 99));
  CHECK(end.has_value());
  CHECK_NEAR(*end, 8500.0, 0.01);
}

TEST(a_command_animates_the_whole_way_when_close_or_over_rows_not_mounted) {
  Container core;
  layOut(core, 100, 0.0);
  CHECK(!commandApproachOffset(core, 0.0, FAR_COMMAND_WINDOWS * WINDOW_HEIGHT, rowsFrom(0, 40)).has_value());
  // The target's rows are not mounted, or too few of them to fill its window.
  CHECK(!commandApproachOffset(core, 0.0, 5000.0, rowsFrom(0, 10)).has_value());
  CHECK(!commandApproachOffset(core, 0.0, 5000.0, rowsFrom(50, 54)).has_value());
  // Rows mounted only from the target on leave nothing to animate over.
  CHECK(!commandApproachOffset(core, 0.0, 5000.0, rowsFrom(50, 70)).has_value());
}

TEST(the_row_at_an_offset_covers_it) {
  Container core;
  layOut(core, 100, 0.0);
  CHECK_EQ(rowIndexAtOffset(core, 0.0), std::size_t{0});
  CHECK_EQ(rowIndexAtOffset(core, 2000.0), std::size_t{20});
  CHECK_EQ(rowIndexAtOffset(core, 2099.0), std::size_t{20});
  CHECK_EQ(rowIndexAtOffset(core, 1.0e9), std::size_t{99});
  Container empty;
  CHECK_EQ(rowIndexAtOffset(empty, 100.0), UNDEFINED_INDEX);
}

TEST(a_platform_command_index_converts_to_an_index_and_back) {
  CHECK_EQ(scrollCommandIndexFromDouble(40.0), std::size_t{40});
  CHECK_EQ(scrollCommandIndexFromDouble(40.7), std::size_t{40});
  CHECK_EQ(scrollCommandIndexFromDouble(-3.0), SCROLL_TO_END_INDEX);
  CHECK_EQ(scrollCommandIndexFromDouble(-4.0), SCROLL_TO_OFFSET_INDEX);
  CHECK_EQ(scrollCommandIndexFromDouble(-1.0), UNDEFINED_INDEX);
  CHECK_EQ(scrollCommandIndexFromDouble(-2.0), UNDEFINED_INDEX);
  CHECK_EQ(scrollCommandIndexFromDouble(std::numeric_limits<double>::quiet_NaN()), UNDEFINED_INDEX);
  CHECK_EQ(scrollCommandIndexFromDouble(std::numeric_limits<double>::infinity()), UNDEFINED_INDEX);
  CHECK_EQ(scrollCommandIndexFromDouble(1.0e30), UNDEFINED_INDEX);
  CHECK_EQ(scrollCommandIndexToDouble(40), 40.0);
  CHECK_EQ(scrollCommandIndexToDouble(SCROLL_TO_END_INDEX), -3.0);
  CHECK_EQ(scrollCommandIndexToDouble(SCROLL_TO_OFFSET_INDEX), -4.0);
  CHECK_EQ(scrollCommandIndexToDouble(UNDEFINED_INDEX), -2.0);
}

TEST(anchor_is_the_first_row_reaching_into_the_viewport) {
  Container core;
  layOut(core, 100, 1250.0);
  auto anchor = anchorStateAt(core, core.getOffset());
  CHECK(anchor.has_value());
  CHECK(anchor->key == "k12");
  CHECK_NEAR(anchor->offset, core.getOffset() - 1200.0, 0.01);
}

TEST(anchor_is_empty_before_the_first_layout) {
  Container core;
  CHECK(!anchorStateAt(core, 0.0).has_value());
}

TEST(page_scroll_moves_one_window_inside_the_content) {
  CHECK_EQ(pageScrollTarget(100.0, 600.0, 2000.0, 1), 700.0);
  CHECK_EQ(pageScrollTarget(100.0, 600.0, 2000.0, -1), 0.0);
  CHECK_EQ(pageScrollTarget(1800.0, 600.0, 2000.0, 1), 2000.0);
  CHECK_EQ(pageScrollTarget(100.0, 600.0, -5.0, 1), 0.0);
}
