#include "TestFramework.hpp"
#include "TestHelpers.hpp"
#include <shadowlist-core/Virtualizer.hpp>

#include <cmath>
#include <limits>
#include <string>
#include <vector>

using namespace slt;
using namespace azimgd::shadowlist;

namespace {
constexpr double NOT_A_NUMBER = std::numeric_limits<double>::quiet_NaN();
constexpr double ENDLESS = std::numeric_limits<double>::infinity();

/*
 * A three column grid whose first row spans every column. Five rows leave padding leaves in
 * the range tree, which holds eight.
 */
FrameInput spanGridFrame(std::size_t count, double windowWidth) {
  FrameInput input = inputFor(keysFor(count), 0.0);
  input.windowWidth = windowWidth;
  input.windowHeight = 300.0;
  input.numberOfColumns = 3;
  input.rowSpans.assign(count, 1);
  input.rowSpans[0] = 3;
  input.estimatedRowSize = {windowWidth / 3.0, 50.0};
  return input;
}

bool measuredRangeIsInside(const Container& container) {
  IndexRange measured = container.getMeasuredRange();
  return measured.isEmpty() || (measured.low <= measured.high && measured.high < container.getRowCount());
}

/*
 * Give every row a real size, taking the cross size the core placed it with.
 */
void measureEveryRow(Container& container, double size) {
  for (std::size_t index = 0; index < container.getRowCount(); ++index) {
    const Row& row = container.revision.rows[index];
    Virtualizer::updateRowAtIndex(
      container, index, container.horizontal ? Size{size, row.height} : Size{row.width, size});
  }
}

/*
 * Run frames the way a resting host does, reporting back the offset the core asked for.
 */
void settle(Container& container, FrameInput input, int frames = 12) {
  for (int frame = 0; frame < frames; ++frame) {
    input.offsetY = container.revision.offsetY;
    Virtualizer::update(container, input);
  }
}

/*
 * An inverted chat of count measured rows resting on its bottom.
 */
FrameInput openInvertedChat(Container& container, std::size_t count) {
  FrameInput input = inputFor(keysFor(count), 0.0);
  input.inverted = true;
  input.followAppends = true;
  Virtualizer::update(container, input);
  measureEveryRow(container, 100.0);
  settle(container, input);
  return input;
}
}

TEST(span_grid_keeps_its_measured_range_inside_the_rows_when_overscan_is_not_a_number) {
  Container container;
  FrameInput input = spanGridFrame(5, 300.0);
  input.overscan = NOT_A_NUMBER;
  Virtualizer::update(container, input);
  CHECK(container.state.hasRowSpans);
  CHECK(measuredRangeIsInside(container));
  Virtualizer::update(container, input);
  CHECK(measuredRangeIsInside(container));
  CHECK_EQ(container.overscan, 0.0);
}

TEST(span_grid_takes_an_endless_overscan_before_the_window_has_a_size) {
  Container container;
  FrameInput input = spanGridFrame(5, 300.0);
  input.overscan = ENDLESS;
  input.windowHeight = 0.0;
  Virtualizer::update(container, input);
  CHECK(measuredRangeIsInside(container));
  input.windowHeight = 300.0;
  Virtualizer::update(container, input);
  CHECK(measuredRangeIsInside(container));
  // An endless overscan measures every row once the window has a size.
  CHECK_EQ(container.getMeasuredRange().low, std::size_t(0));
  CHECK_EQ(container.getMeasuredRange().high, std::size_t(4));
}

TEST(frame_with_an_offset_or_window_that_is_not_a_number_runs_on_the_last_known_values) {
  Container container;
  FrameInput input = spanGridFrame(5, 300.0);
  Virtualizer::update(container, input);
  input.offsetY = 20.0;
  Virtualizer::update(container, input);

  FrameInput broken = input;
  broken.offsetY = NOT_A_NUMBER;
  broken.windowHeight = NOT_A_NUMBER;
  broken.windowWidth = ENDLESS;
  broken.headerSize = NOT_A_NUMBER;
  broken.footerSize = -ENDLESS;
  Virtualizer::update(container, broken);
  CHECK_EQ(container.revision.offsetY, 20.0);
  CHECK_EQ(container.revision.windowHeight, 300.0);
  CHECK_EQ(container.revision.windowWidth, 300.0);
  CHECK_EQ(container.headerSize, 0.0);
  CHECK_EQ(container.footerSize, 0.0);
  CHECK(std::isfinite(container.revision.contentHeight));
  CHECK(measuredRangeIsInside(container));
  for (const Row& row : container.revision.rows) {
    CHECK(std::isfinite(row.offsetY));
  }
}

TEST(row_size_that_is_not_a_number_is_no_measurement) {
  Container container;
  FrameInput input = inputFor(keysFor(20), 0.0);
  Virtualizer::update(container, input);

  CHECK(!Virtualizer::applyRowSize(container, 2, {WINDOW_WIDTH, NOT_A_NUMBER}));
  CHECK(!Virtualizer::applyRowSize(container, 3, {ENDLESS, 80.0}));
  Virtualizer::updateRowAtIndex(container, 4, {NOT_A_NUMBER, NOT_A_NUMBER});
  CHECK(!container.revision.rows[2].measured);
  CHECK(!container.revision.rows[3].measured);
  CHECK_EQ(container.revision.rows[2].height, ESTIMATED_ROW_HEIGHT);
  CHECK_EQ(container.revision.measuredRealCount, std::size_t(0));

  Virtualizer::updateRowAtIndex(container, 0, {WINDOW_WIDTH, 60.0});
  Virtualizer::update(container, input);
  CHECK_EQ(container.revision.averageRowHeight, 60.0);
  CHECK(std::isfinite(container.revision.contentHeight));
  for (const Row& row : container.revision.rows) {
    CHECK(std::isfinite(row.offsetY));
    CHECK(std::isfinite(row.height));
  }
}

TEST(negative_row_size_counts_as_zero) {
  Container container;
  FrameInput input = inputFor(keysFor(20), 0.0);
  Virtualizer::update(container, input);
  Virtualizer::updateRowAtIndex(container, 1, {WINDOW_WIDTH, -40.0});
  Virtualizer::update(container, input);
  CHECK_EQ(container.revision.rows[1].height, 0.0);
  CHECK(container.revision.rows[1].measured);
  for (std::size_t index = 1; index < container.getRowCount(); ++index) {
    CHECK(offsetOf(container, index) >= offsetOf(container, index - 1));
  }
}

TEST(predicted_size_that_is_not_a_number_is_dropped) {
  Container container;
  FrameInput input = inputFor(keysFor(20), 0.0);
  Virtualizer::update(container, input);

  container.setPredictedSize("k5", {WINDOW_WIDTH, NOT_A_NUMBER});
  CHECK(container.state.predictedSizes.empty());
  CHECK_EQ(Virtualizer::applyPredictedRowSize(container, "k6", {ENDLESS, 70.0}), UNDEFINED_INDEX);
  CHECK(!container.revision.rows[6].predicted);
  CHECK_EQ(container.revision.rows[6].height, ESTIMATED_ROW_HEIGHT);

  container.setPredictedSize("k7", {WINDOW_WIDTH, -10.0});
  Virtualizer::update(container, input);
  CHECK(container.revision.rows[7].predicted);
  CHECK_EQ(container.revision.rows[7].height, 0.0);
  CHECK(std::isfinite(container.revision.contentHeight));
}

TEST(span_rows_keep_their_measurement_across_a_key_change_at_a_fractional_width) {
  // A 1080 pixel screen at a density of 2.625. A third of it times three is not it again.
  double windowWidth = 1080.0 / 2.625;
  Container container;
  FrameInput input = spanGridFrame(6, windowWidth);
  Virtualizer::update(container, input);
  measureEveryRow(container, 40.0);
  Virtualizer::update(container, input);
  CHECK(container.revision.rows[0].measured);
  std::size_t measuredBefore = container.revision.measuredRealCount;

  input.keys.push_back("added");
  input.rowSpans.push_back(1);
  Virtualizer::update(container, input);
  for (std::size_t index = 0; index < 6; ++index) {
    CHECK(container.revision.rows[index].measured);
  }
  CHECK_EQ(container.revision.measuredRealCount, measuredBefore);
}

TEST(single_column_rows_with_a_span_source_keep_their_measurement_across_a_key_change) {
  Container container;
  FrameInput input = inputFor(keysFor(6), 0.0);
  input.rowSpans.assign(6, 1);
  Virtualizer::update(container, input);
  // Rows narrower than the window, like cells inside a padded list.
  for (std::size_t index = 0; index < 6; ++index) {
    Virtualizer::updateRowAtIndex(container, index, {WINDOW_WIDTH - 32.0, 40.0});
  }
  Virtualizer::update(container, input);
  std::uint64_t spansVersion = container.state.rowSpansVersion;

  input.keys.push_back("added");
  input.rowSpans.push_back(1);
  Virtualizer::update(container, input);
  for (std::size_t index = 0; index < 6; ++index) {
    CHECK(container.revision.rows[index].measured);
  }
  CHECK_EQ(container.state.rowSpansVersion, spansVersion);

  // A new window width still asks for every row again.
  input.windowWidth = WINDOW_WIDTH + 100.0;
  Virtualizer::update(container, input);
  CHECK(!container.revision.rows[0].measured);
}

TEST(scroll_to_row_issued_with_an_append_wins_over_following_the_bottom) {
  Container container;
  FrameInput input = openInvertedChat(container, 50);
  double bottom = container.revision.contentHeight - WINDOW_HEIGHT;
  CHECK_NEAR(container.revision.offsetY, bottom, 1.0);
  CHECK(container.state.invertedInitialized);

  container.scrollToRow(5);
  input.keys.push_back("added");
  input.offsetY = container.revision.offsetY;
  Virtualizer::update(container, input);
  CHECK(!container.state.pendingScrollToEnd);
  CHECK(container.state.operation.has_value());
  CHECK(container.state.operation->type == OperationType::ScrollToKey);
  settle(container, input);
  CHECK_NEAR(container.revision.offsetY, offsetOf(container, 5), 1.0);
}

TEST(scroll_to_row_issued_with_a_window_resize_wins_over_following_the_bottom) {
  Container container;
  FrameInput input = openInvertedChat(container, 50);
  // A newest row with only a guessed size: the bottom is not settled, and a resize follows it.
  input.keys.push_back("added");
  settle(container, input);

  container.scrollToRow(5);
  input.windowHeight = WINDOW_HEIGHT - 300.0;
  input.offsetY = container.revision.offsetY;
  Virtualizer::update(container, input);
  CHECK(!container.state.pendingScrollToEnd);
  CHECK(container.state.operation.has_value());
  CHECK(container.state.operation->type == OperationType::ScrollToKey);
  settle(container, input);
  CHECK_NEAR(container.revision.offsetY, offsetOf(container, 5), 1.0);
}

TEST(scroll_to_start_issued_with_an_append_wins_over_following_the_bottom) {
  Container container;
  FrameInput input = openInvertedChat(container, 50);

  container.scrollToStart();
  input.keys.push_back("added");
  input.offsetY = container.revision.offsetY;
  Virtualizer::update(container, input);
  CHECK(!container.state.pendingScrollToEnd);
  settle(container, input);
  CHECK_NEAR(container.revision.offsetY, 0.0, 1.0);
}

TEST(scroll_to_row_requested_before_any_row_exists_waits_for_the_rows) {
  Container container;
  FrameInput input = inputFor({}, 0.0);
  container.scrollToRow(30);
  Virtualizer::update(container, input);
  Virtualizer::update(container, input);
  CHECK_EQ(container.state.scrollToRowTarget, std::size_t(30));
  // Nothing to land yet. A host must not keep running frames for it.
  CHECK(!container.hasPendingCommand());

  input.keys = keysFor(100);
  Virtualizer::update(container, input);
  CHECK_EQ(container.state.scrollToRowTarget, UNDEFINED_INDEX);
  settle(container, input);
  CHECK_NEAR(container.revision.offsetY, offsetOf(container, 30), 1.0);
}

TEST(scroll_index_prop_set_before_any_row_exists_scrolls_once_the_rows_arrive) {
  Container container;
  FrameInput input = inputFor({}, 0.0);
  container.requestScrollToRow(UNDEFINED_INDEX, 0.0, 30);
  Virtualizer::update(container, input);

  input.keys = keysFor(100);
  for (int frame = 0; frame < 12; ++frame) {
    container.requestScrollToRow(UNDEFINED_INDEX, 0.0, 30);
    input.offsetY = container.revision.offsetY;
    Virtualizer::update(container, input);
  }
  CHECK_NEAR(container.revision.offsetY, offsetOf(container, 30), 1.0);
}

TEST(scroll_to_end_requested_before_any_row_exists_waits_for_the_rows) {
  Container container;
  FrameInput input = inputFor({}, 0.0);
  container.scrollToEnd();
  Virtualizer::update(container, input);
  CHECK(container.state.pendingScrollToEnd);
  CHECK(!container.hasPendingCommand());

  input.keys = keysFor(100);
  Virtualizer::update(container, input);
  measureEveryRow(container, 100.0);
  settle(container, input);
  CHECK_NEAR(container.revision.offsetY, container.revision.contentHeight - WINDOW_HEIGHT, 1.0);
  CHECK(!container.state.pendingScrollToEnd);
}

TEST(scroll_to_row_past_the_end_of_a_list_with_rows_is_still_dropped) {
  Container container;
  FrameInput input = inputFor(keysFor(10), 0.0);
  Virtualizer::update(container, input);
  container.scrollToRow(30);
  Virtualizer::update(container, input);
  CHECK_EQ(container.state.scrollToRowTarget, UNDEFINED_INDEX);
  CHECK(!container.state.operation.has_value());
}
