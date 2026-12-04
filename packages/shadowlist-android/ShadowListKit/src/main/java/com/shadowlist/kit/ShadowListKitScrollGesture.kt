package com.shadowlist.kit

import android.graphics.Canvas
import android.view.MotionEvent
import android.view.VelocityTracker
import android.view.ViewConfiguration
import android.widget.OverScroller
import androidx.core.view.ViewCompat
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt
import kotlin.math.roundToLong

/*
 * Touch scrolling, flings and animated scrolls of one list. Reports the gesture phase the
 * core needs: tracking while a finger moves the list, settling while it coasts or eases onto a
 * snap point, and animating while it runs a scroll command. A nested
 * scrolling parent, like a collapsing toolbar, gets its share of every move before and after
 * the list, and what nobody takes pulls the edge effect.
 */
internal class ShadowListKitScrollGesture(private val list: ShadowListKitListView) {
  companion object {
    private const val SNAP_MIN_DURATION_MS = 200L
    private const val SNAP_MAX_DURATION_MS = 800L

    /*
     * The scroller runs from 0 to this for a command animation and only times it.
     */
    private const val COMMAND_PROGRESS = 1 shl 16
  }

  private val configuration = ViewConfiguration.get(list.context)
  private val touchSlop = configuration.scaledTouchSlop
  private val minFlingVelocity = configuration.scaledMinimumFlingVelocity
  private val maxFlingVelocity = configuration.scaledMaximumFlingVelocity
  private val scroller = OverScroller(list.context)
  private var velocityTracker: VelocityTracker? = null
  private val edges = ShadowListKitEdgeEffects(list)
  private val consumed = IntArray(2)
  private val offsetInWindow = IntArray(2)

  /*
   * A finger moves the list.
   */
  var isTracking = false
    private set

  /*
   * The list coasts after a fling or eases onto a snap point.
   */
  var isSettling = false
    private set

  /*
   * The scroller runs an animated scroll command.
   */
  private var isAnimating = false

  /*
   * A command animation follows its target as rows get measured, and keeps the corrections
   * the core makes on the way instead of undoing them on the next frame.
   */
  private var commandTarget: (() -> Int)? = null
  private var commandFrom = 0
  private var commandWritten = 0

  /*
   * A free fling hands its moves to a nested parent too. The scroller then runs unbounded and
   * only its steps count. A snapping fling and animated commands go to fixed offsets instead.
   */
  private var flingSteps = false
  private var previousFlingPosition = 0

  private var activePointer = MotionEvent.INVALID_POINTER_ID
  private var downX = 0f
  private var downY = 0f
  private var previousAlong = 0f
  private var previousCross = 0f

  /*
   * A touch that stopped a fling never counts as a tap.
   */
  private var caughtScroll = false
  private var moved = false

  private val axis: Int
    get() = if (list.horizontal) ViewCompat.SCROLL_AXIS_HORIZONTAL else ViewCompat.SCROLL_AXIS_VERTICAL

  /*
   * Every event passes here first, to tell taps from scrolls.
   */
  fun observe(event: MotionEvent) {
    trackVelocity(event)
    when (event.actionMasked) {
      MotionEvent.ACTION_DOWN -> {
        downX = event.x
        downY = event.y
        moved = false
        caughtScroll = isSettling || isAnimating
        if (!caughtScroll) list.selection.highlightDown(event.x, event.y)
      }

      MotionEvent.ACTION_MOVE -> {
        if (!moved && (abs(event.x - downX) > touchSlop || abs(event.y - downY) > touchSlop)) {
          moved = true
          list.selection.cancelHighlight()
        }
      }

      // A touch of two fingers is never a tap.
      MotionEvent.ACTION_POINTER_DOWN -> {
        moved = true
        list.selection.cancelHighlight()
      }

      MotionEvent.ACTION_UP -> {
        if (!moved && !caughtScroll && !isTracking) list.handleTap(event.x, event.y)
        list.selection.cancelHighlight()
      }

      MotionEvent.ACTION_CANCEL -> list.selection.cancelHighlight()
    }
  }

  fun intercept(event: MotionEvent): Boolean {
    when (event.actionMasked) {
      MotionEvent.ACTION_DOWN -> beginTouch(event)
      MotionEvent.ACTION_MOVE -> if (!isTracking) startTrackingIfMoved(event)
      MotionEvent.ACTION_POINTER_UP -> pointerUp(event)
      MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> endTouch(false)
    }
    return isTracking
  }

  fun touch(event: MotionEvent): Boolean {
    when (event.actionMasked) {
      MotionEvent.ACTION_DOWN -> beginTouch(event)

      MotionEvent.ACTION_MOVE -> moveTouch(event)

      MotionEvent.ACTION_POINTER_UP -> pointerUp(event)

      MotionEvent.ACTION_UP -> {
        // The lift says where the finger got to. A busy app can miss the moves on the way there.
        if (isTracking) moveTouch(event)
        endTouch(true)
      }

      MotionEvent.ACTION_CANCEL -> endTouch(false)
    }
    return true
  }

  private fun beginTouch(event: MotionEvent) {
    activePointer = event.getPointerId(0)
    previousAlong = list.along(event.x, event.y)
    previousCross = list.cross(event.x, event.y)
    list.gestureBegan()
    list.startNestedScroll(axis, ViewCompat.TYPE_TOUCH)
    if (!scroller.isFinished) {
      // A touch on a moving list stops it and takes over right away. It holds nothing.
      list.scrollTrackingStarted()
      scroller.abortAnimation()
      endFlingSteps()
      isSettling = false
      isAnimating = false
      isTracking = true
      list.parent?.requestDisallowInterceptTouchEvent(true)
    }
  }

  /*
   * The finger the list follows lifted while another one stays down. The list follows that one
   * from where it is now.
   */
  private fun pointerUp(event: MotionEvent) {
    val lifted = event.actionIndex
    if (event.getPointerId(lifted) != activePointer) return
    val next = if (lifted == 0) 1 else 0
    activePointer = event.getPointerId(next)
    downX = event.getX(next)
    downY = event.getY(next)
    previousAlong = list.along(downX, downY)
    previousCross = list.cross(downX, downY)
  }

  private fun startTrackingIfMoved(event: MotionEvent) {
    val pointer = event.findPointerIndex(activePointer)
    if (pointer < 0) return
    val along = list.along(event.getX(pointer), event.getY(pointer))
    val cross = list.cross(event.getX(pointer), event.getY(pointer))
    val alongDelta = abs(along - list.along(downX, downY))
    val crossDelta = abs(cross - list.cross(downX, downY))
    if (alongDelta > touchSlop && alongDelta > crossDelta) {
      isTracking = true
      previousAlong = along
      list.parent?.requestDisallowInterceptTouchEvent(true)
      list.scrollTrackingStarted()
    }
  }

  private fun moveTouch(event: MotionEvent) {
    if (!isTracking) {
      startTrackingIfMoved(event)
      return
    }
    val pointer = event.findPointerIndex(activePointer)
    if (pointer < 0) return
    val along = list.along(event.getX(pointer), event.getY(pointer))
    previousCross = list.cross(event.getX(pointer), event.getY(pointer))
    var delta = (previousAlong - along).roundToInt()
    if (delta == 0) return
    previousAlong -= delta
    // A pulled refresh spinner takes a move back toward the content first.
    if (delta > 0 && list.refresh.isPulling) {
      delta = list.refresh.pushBack(delta)
      if (delta == 0) return
    }
    val left = scrollWithParent(delta, ViewCompat.TYPE_TOUCH)
    if (left < 0 && list.canPullToRefresh) {
      list.refresh.pullBy(-left)
    } else if (left != 0) {
      edges.pull(left, previousCross)
    } else if (!edges.isFinished) {
      edges.release()
    }
  }

  /*
   * Move by delta along the axis. A nested parent takes its share first, the list takes what
   * fits before its ends, and the parent gets the rest. Returns what nobody took.
   */
  private fun scrollWithParent(delta: Int, type: Int): Int {
    var remaining = delta
    consumed[0] = 0
    consumed[1] = 0
    if (list.dispatchNestedPreScroll(alongX(remaining), alongY(remaining), consumed, offsetInWindow, type)) {
      remaining -= alongOf(consumed)
      followParent(type)
    }
    val before = list.offset
    val next = min(max(before + remaining, 0), list.maxOffset)
    if (next != before) {
      if (list.horizontal) list.scrollTo(next, 0) else list.scrollTo(0, next)
    }
    val taken = next - before
    remaining -= taken
    consumed[0] = 0
    consumed[1] = 0
    list.dispatchNestedScroll(
      alongX(taken),
      alongY(taken),
      alongX(remaining),
      alongY(remaining),
      offsetInWindow,
      type,
      consumed
    )
    remaining -= alongOf(consumed)
    followParent(type)
    return remaining
  }

  /*
   * The parent moved the list on screen. The finger stays put on screen and moved the other way
   * in the list's coordinates.
   */
  private fun followParent(type: Int) {
    if (type == ViewCompat.TYPE_TOUCH) previousAlong -= alongOf(offsetInWindow)
    offsetInWindow[0] = 0
    offsetInWindow[1] = 0
  }

  private fun alongX(value: Int): Int = if (list.horizontal) value else 0
  private fun alongY(value: Int): Int = if (list.horizontal) 0 else value
  private fun alongOf(pair: IntArray): Int = if (list.horizontal) pair[0] else pair[1]

  private fun endTouch(allowFling: Boolean) {
    val wasTracking = isTracking
    isTracking = false
    activePointer = MotionEvent.INVALID_POINTER_ID
    edges.release()
    list.stopNestedScroll(ViewCompat.TYPE_TOUCH)
    if (list.refresh.isPulling) list.refreshReleased()
    if (wasTracking) endDragging(allowFling && flingWithParent(currentVelocity()))
  }

  /*
   * The finger let go of a list it moved. A fling or a snap settles it, otherwise its scroll
   * ends here.
   */
  private fun endDragging(flung: Boolean) {
    val settles = flung || startSnapSettle()
    list.draggingEnded(settles)
    if (!settles) list.scrollingEnded()
  }

  /*
   * A down starts a fresh velocity, the rest of the touch adds to it.
   */
  private fun trackVelocity(event: MotionEvent) {
    if (event.actionMasked == MotionEvent.ACTION_DOWN) velocityTracker?.clear()
    val tracker = velocityTracker ?: VelocityTracker.obtain().also { velocityTracker = it }
    tracker.addMovement(event)
  }

  private fun currentVelocity(): Float {
    val tracker = velocityTracker ?: return 0f
    tracker.computeCurrentVelocity(1000, maxFlingVelocity.toFloat())
    return -(if (list.horizontal) tracker.xVelocity else tracker.yVelocity)
  }

  /*
   * A nested parent may take the whole fling. Otherwise it hears about it and the list coasts.
   */
  private fun flingWithParent(velocity: Float): Boolean {
    if (abs(velocity) < minFlingVelocity) return false
    val vx = if (list.horizontal) velocity else 0f
    val vy = if (list.horizontal) 0f else velocity
    if (list.dispatchNestedPreFling(vx, vy)) return false
    list.dispatchNestedFling(vx, vy, true)
    return fling(velocity)
  }

  /*
   * Coast with the finger's velocity. A snapping list ends the fling on a row edge.
   */
  private fun fling(velocity: Float): Boolean {
    val start = list.offset
    if (list.horizontal) {
      scroller.fling(start, 0, velocity.roundToInt(), 0, 0, list.maxOffset, 0, 0)
    } else {
      scroller.fling(0, start, 0, velocity.roundToInt(), 0, 0, 0, list.maxOffset)
    }
    val end = if (list.horizontal) scroller.finalX else scroller.finalY
    val snapped = list.snapTarget(end)
    scroller.abortAnimation()
    if (snapped != end) {
      startScroll(start, snapped, snapDuration(abs(snapped - start), abs(velocity)))
    } else {
      startFlingSteps(velocity)
    }
    isSettling = true
    list.postInvalidateOnAnimation()
    return true
  }

  /*
   * A free fling runs unbounded. Each frame's step goes through scrollWithParent, which lets a
   * parent take the part past the list's ends.
   */
  private fun startFlingSteps(velocity: Float) {
    flingSteps = true
    previousFlingPosition = 0
    list.startNestedScroll(axis, ViewCompat.TYPE_NON_TOUCH)
    val bound = Int.MAX_VALUE / 2
    if (list.horizontal) {
      scroller.fling(0, 0, velocity.roundToInt(), 0, -bound, bound, 0, 0)
    } else {
      scroller.fling(0, 0, 0, velocity.roundToInt(), 0, 0, -bound, bound)
    }
  }

  private fun endFlingSteps() {
    if (!flingSteps) return
    flingSteps = false
    list.stopNestedScroll(ViewCompat.TYPE_NON_TOUCH)
  }

  /*
   * A decelerating move covers its distance in about twice the time the start velocity would.
   */
  private fun snapDuration(distance: Int, velocity: Float): Long =
    (2000f * distance / velocity).roundToLong().coerceIn(SNAP_MIN_DURATION_MS, SNAP_MAX_DURATION_MS)

  /*
   * Ease a list at rest off an item edge onto the nearest one. Returns whether it moves.
   */
  private fun startSnapSettle(): Boolean {
    val snapped = list.snapTarget(list.offset)
    if (snapped == list.offset) return false
    isSettling = true
    startScroll(list.offset, snapped, ShadowListKitCore.SETTLE_DURATION_MS)
    list.postInvalidateOnAnimation()
    return true
  }

  private fun startScroll(from: Int, to: Int, durationMs: Long) {
    if (list.horizontal) {
      scroller.startScroll(from, 0, to - from, 0, durationMs.toInt())
    } else {
      scroller.startScroll(0, from, 0, to - from, durationMs.toInt())
    }
  }

  /*
   * Animate to an offset for a scroll command. It ends in list.scrollAnimationEnded.
   */
  fun animateTo(target: Int, currentTarget: (() -> Int)? = null) {
    scroller.abortAnimation()
    endFlingSteps()
    isSettling = false
    isAnimating = true
    commandTarget = currentTarget
    if (currentTarget != null) {
      commandFrom = list.offset
      commandWritten = list.offset
      startScroll(0, COMMAND_PROGRESS, ShadowListKitCore.COMMAND_DURATION_MS)
    } else {
      startScroll(list.offset, target, ShadowListKitCore.COMMAND_DURATION_MS)
    }
    list.postInvalidateOnAnimation()
  }

  /*
   * One frame of a command animation. A correction since the last frame moves the start
   * with it, and the target is read again.
   */
  private fun stepCommand(progress: Int, target: () -> Int) {
    commandFrom += list.offset - commandWritten
    val fraction = progress.toDouble() / COMMAND_PROGRESS
    val position = (commandFrom + (target() - commandFrom) * fraction).roundToInt()
    if (position != list.offset) {
      if (list.horizontal) list.scrollTo(position, 0) else list.scrollTo(0, position)
    }
    commandWritten = list.offset
  }

  fun computeScroll() {
    if (!isSettling && !isAnimating) return
    if (scroller.computeScrollOffset()) {
      val position = if (list.horizontal) scroller.currX else scroller.currY
      val command = if (isAnimating) commandTarget else null
      if (flingSteps) {
        stepFling(position)
      } else if (command != null) {
        stepCommand(position, command)
      } else if (position != list.offset) {
        if (list.horizontal) list.scrollTo(position, 0) else list.scrollTo(0, position)
      }
      if (!scroller.isFinished) {
        list.postInvalidateOnAnimation()
        return
      }
    }
    val animated = isAnimating
    endFlingSteps()
    isSettling = false
    isAnimating = false
    commandTarget = null
    if (animated) list.scrollAnimationEnded() else list.deceleratingEnded()
  }

  /*
   * One frame of a free fling. A step nobody takes means it hit an end: the edge absorbs the
   * velocity and the fling stops.
   */
  private fun stepFling(position: Int) {
    val delta = position - previousFlingPosition
    previousFlingPosition = position
    if (delta == 0) return
    val left = scrollWithParent(delta, ViewCompat.TYPE_NON_TOUCH)
    if (left != 0) {
      edges.absorb(if (left < 0) -abs(scroller.currVelocity) else abs(scroller.currVelocity))
      scroller.abortAnimation()
    }
  }

  /*
   * Draw the edge effects over the content. Returns whether they need another frame.
   */
  fun drawEdges(canvas: Canvas): Boolean = edges.draw(canvas)

  /*
   * A swipe or a menu took the touch. Let go of it without a fling or a tap. A list the finger
   * was moving settles or ends its scroll as a lift without velocity would.
   */
  fun abandon() {
    val wasTracking = isTracking
    moved = true
    isTracking = false
    activePointer = MotionEvent.INVALID_POINTER_ID
    edges.release()
    list.stopNestedScroll(ViewCompat.TYPE_TOUCH)
    if (wasTracking) endDragging(false)
  }

  /*
   * Give the velocity tracker back to its pool. The next touch obtains a new one.
   */
  fun releaseTracker() {
    velocityTracker?.recycle()
    velocityTracker = null
  }

  /*
   * The list left its window. A touch it never heard end lets go, and any motion stops.
   */
  fun reset() {
    stop()
    isTracking = false
    activePointer = MotionEvent.INVALID_POINTER_ID
    edges.release()
  }

  /*
   * Stop a fling, a settle or a command animation where it is. A command's target goes with it.
   */
  fun stop() {
    if (!scroller.isFinished) scroller.abortAnimation()
    endFlingSteps()
    isSettling = false
    isAnimating = false
    commandTarget = null
  }
}
