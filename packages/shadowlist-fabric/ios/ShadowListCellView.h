#pragma once

#import <React/RCTViewComponentView.h>
#import "ShadowListCompat.h"

NS_ASSUME_NONNULL_BEGIN

/*
 * nativeAccessibilityActions are native VoiceOver actions, like the drag Move up and Move down,
 * added after any from props. RCTViewComponentView builds accessibilityCustomActions from props
 * and ignores the setter. closeSwipeActionsAnimated: slides a swiped row back. swipeOpen is a row
 * showing its swipe actions, also while they slide closed. swipedOut is a row slid all the way out by a full swipe, waiting for
 * its removal. underPinnedCopy is whether the pinned section header overlay shows this row in
 * its place. The row is then not drawn and not in the accessibility tree, whatever hidden it was
 * given, which is kept for when the overlay moves on.
 */
@interface ShadowListCellView : RCTViewComponentView
@property (nonatomic, copy, nullable) NSArray<SLAccessibilityCustomAction *> *nativeAccessibilityActions;
@property (nonatomic, readonly, getter=isSwipeOpen) BOOL swipeOpen;
@property (nonatomic, readonly, getter=isSwipedOut) BOOL swipedOut;
@property (nonatomic, getter=isUnderPinnedCopy) BOOL underPinnedCopy;
- (void)closeSwipeActionsAnimated:(BOOL)animated;
@end

NS_ASSUME_NONNULL_END
