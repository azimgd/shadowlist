#import "ShadowListView.h"
#import "ShadowListCellView.h"
#import "ShadowListView+Private.h"

#include <algorithm>

/*
 * Move a pinned view along the scroll axis. Skips the write when nothing changed, since
 * pinning runs several times per frame.
 */
static inline void SLSetTranslation(RCTUIView *view, BOOL horizontal, CGFloat translation)
{
  CGAffineTransform transform = horizontal ? CGAffineTransformMakeTranslation(translation, 0.0)
                                           : CGAffineTransformMakeTranslation(0.0, translation);
  if (!CGAffineTransformEqualToTransform(view.transform, transform)) {
    view.transform = transform;
  }
}

/*
 * Show or hide a pinned view, skipping the write when nothing changed.
 */
static inline void SLSetHidden(RCTUIView *view, BOOL hidden)
{
  if (view.hidden != hidden) {
    view.hidden = hidden;
  }
}

/*
 * Sticky pinning for the header, footer and section-header overlay.
 */
@implementation ShadowListView (Sticky)

/*
 * Pin the sticky header and footer to the visible area. The footer lands back in its
 * normal spot when the list is scrolled all the way to the end.
 */
- (void)applyStickyTransforms:(BOOL)accumulate
{
  CGPoint offset = _scrollView.contentOffset;
  CGSize window = _scrollView.bounds.size;
  CGSize content = _scrollView.contentSize;

  azimgd::shadowlist::StickyInput input;
  input.offset = _horizontal ? offset.x : offset.y;
  input.windowSize = _horizontal ? window.width : window.height;
  input.contentSize = _horizontal ? content.width : content.height;
  input.hasHeader = _stickyHeaderView != nil;
  input.headerSize = _stickyHeaderView
                       ? (_horizontal ? _stickyHeaderView.bounds.size.width : _stickyHeaderView.bounds.size.height)
                       : 0.0;
  input.stickyHeader = _stickyHeader;
  input.autoHideHeader = _autoHideHeader;
  input.hasFooter = _stickyFooterView != nil;
  input.footerSize = _stickyFooterView
                       ? (_horizontal ? _stickyFooterView.bounds.size.width : _stickyFooterView.bounds.size.height)
                       : 0.0;
  // The footer rests at the end of the content.
  input.footerStart = input.contentSize - input.footerSize;
  input.stickyFooter = _stickyFooter;
  input.autoHideFooter = _autoHideFooter;
  input.accumulate = accumulate;

  auto translations = azimgd::shadowlist::stickyTranslations(input, _stickyState);
  if (_stickyHeaderView) {
    SLSetTranslation(_stickyHeaderView, _horizontal, translations.header);
  }
  if (_stickyFooterView) {
    SLSetTranslation(_stickyFooterView, _horizontal, translations.footer);
  }

  /*
   * Raise the header and footer first so the section header ends up on top. Only needed
   * after something changed the subview order, not on every scroll frame.
   */
  if (_stickyOrderDirty) {
    _stickyOrderDirty = NO;
    [self bringStickyViewsToFront];
    _overlayOrderDirty = YES;
  }
  [self applyStickySectionHeaders];
}

/*
 * Pin the current section header to the top and let the next one push it up.
 * Hide it when no section is active.
 */
- (void)applyStickySectionHeaders
{
  if (!_sectionHeaderOverlay) {
    [self setPinnedRow:nil];
    return;
  }

  CGFloat axisOffset = _horizontal ? _scrollView.contentOffset.x : _scrollView.contentOffset.y;
  std::size_t count = std::min(_stickyOffsets.size(), _stickySizes.size());
  auto overlay = azimgd::shadowlist::sectionOverlayPosition(
    _stickyOffsets.data(), _stickySizes.data(), _stickyIndices.empty() ? 0 : count, axisOffset);
  if (!overlay.visible) {
    SLSetHidden(_sectionHeaderOverlay, YES);
    [self setPinnedRow:nil];
    return;
  }

  SLSetHidden(_sectionHeaderOverlay, NO);
  SLSetTranslation(_sectionHeaderOverlay, _horizontal, overlay.translation);
  // Sit above the sticky header and footer, which use z 1.
  if (_overlayOrderDirty) {
    _overlayOrderDirty = NO;
    SLRaiseSubview(_contentView, _sectionHeaderOverlay, 2.0);
  }

  // An overlay that renders nothing covers no row.
  CGSize overlaySize = _sectionHeaderOverlay.bounds.size;
  BOOL drawsCopy = (_horizontal ? overlaySize.width : overlaySize.height) > 0.0;
  [self setPinnedRow:drawsCopy ? [self findPinnedRow:axisOffset] : nil];
}

/*
 * The mounted row of the section header the overlay is pinned for, or nil. That header starts
 * at or before the scroll offset, so the overlay sits over its row or the row is off screen.
 */
- (ShadowListCellView *)findPinnedRow:(CGFloat)axisOffset
{
  std::size_t count = std::min({_stickyIndices.size(), _stickyOffsets.size(), _stickySizes.size()});
  const double *offsets = _stickyOffsets.data();
  // The overlay clamps a negative offset the same way.
  std::size_t position = azimgd::shadowlist::pinnedSectionIndex(
    count, std::max<double>(axisOffset, 0.0), [offsets](std::size_t at) { return offsets[at]; });
  if (position == azimgd::shadowlist::UNDEFINED_INDEX) {
    return nil;
  }
  NSInteger rowIndex = _stickyIndices[position];
  ShadowListCellView *pinned = _pinnedRow;
  if (pinned && pinned.superview == _contentView && [self indexOfCellView:pinned] == rowIndex) {
    return pinned;
  }
  for (RCTUIView *subview in _contentView.subviews) {
    if ([subview isKindOfClass:[ShadowListCellView class]] && [self indexOfCellView:subview] == rowIndex) {
      return (ShadowListCellView *)subview;
    }
  }
  return nil;
}

- (void)setPinnedRow:(ShadowListCellView *)row
{
  ShadowListCellView *pinned = _pinnedRow;
  if (row == pinned) {
    return;
  }
  pinned.underPinnedCopy = NO;
  _pinnedRow = row;
  row.underPinnedCopy = YES;
}

/*
 * A row or template is leaving the list. A row hidden under the overlay is shown again before
 * it goes, and so is the row under an overlay that goes.
 */
- (void)stickyViewWillUnmount:(RCTUIView *)view
{
  if (view == _pinnedRow || view == _sectionHeaderOverlay) {
    [self setPinnedRow:nil];
  }
}

/*
 * Keep a pinned header or footer above the rows. Rows sit at z 0, these at z 1.
 */
- (void)bringStickyViewsToFront
{
  if ((_stickyHeader || _autoHideHeader) && _stickyHeaderView) {
    SLRaiseSubview(_contentView, _stickyHeaderView, 1.0);
  }
  if ((_stickyFooter || _autoHideFooter) && _stickyFooterView) {
    SLRaiseSubview(_contentView, _stickyFooterView, 1.0);
  }
}

@end
