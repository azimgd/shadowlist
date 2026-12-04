package com.shadowlist.kit

import android.app.Activity
import android.content.Context
import android.content.Intent
import android.view.View
import android.widget.FrameLayout
import androidx.test.platform.app.InstrumentationRegistry
import kotlin.math.abs
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/*
 * What a list in a window owes its cells and its place: the views of a cell hear when the list
 * shows and hides it, and a list taken out of its window and put back shows the rows it showed.
 */
class ShadowListKitWindowTest {
  /*
   * Records what the window last said about whether it shows.
   */
  private class Probe(context: Context) : View(context) {
    var shown = false

    override fun onVisibilityAggregated(isVisible: Boolean) {
      super.onVisibilityAggregated(isVisible)
      shown = isVisible
    }
  }

  private class Rows :
    ShadowListKitListView.DataSource,
    ShadowListKitListView.Sizing {
    override fun numberOfItems(listView: ShadowListKitListView): Int = 500
    override fun keyForItem(listView: ShadowListKitListView, index: Int): String = "row$index"
    override fun cellForItem(listView: ShadowListKitListView, index: Int): ShadowListKitListCell =
      listView.dequeueReusableCell("row")
    override fun sizeForItem(listView: ShadowListKitListView, index: Int, crossSize: Int): Int = 60
  }

  private val instrumentation = InstrumentationRegistry.getInstrumentation()
  private fun onMain(body: () -> Unit) = instrumentation.runOnMainSync(body)

  private fun fixture(body: (FrameLayout, ShadowListKitListView, List<Probe>) -> Unit) {
    val activity: Activity = instrumentation.startActivitySync(
      Intent().setClassName(
        instrumentation.context.packageName,
        ShadowListKitBoardTestActivity::class.java.name
      ).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
    )
    val probes = ArrayList<Probe>()
    lateinit var list: ShadowListKitListView
    lateinit var root: FrameLayout
    try {
      onMain {
        list = ShadowListKitListView(activity)
        list.registerCell("row") { context ->
          ShadowListKitListCell(context, "row").also { cell ->
            val probe = Probe(context)
            probes.add(probe)
            cell.addView(probe)
          }
        }
        list.dataSource = Rows()
        root = FrameLayout(activity)
        root.addView(list, FrameLayout.LayoutParams(300, 600))
        activity.setContentView(root)
        list.reloadData()
      }
      instrumentation.waitForIdleSync()
      body(root, list, probes)
    } finally {
      onMain { activity.finish() }
      instrumentation.waitForIdleSync()
    }
  }

  @Test fun the_views_of_a_cell_hear_when_the_list_shows_and_hides_it() = fixture { _, list, probes ->
    fun assertProbesFollowCells() {
      assertTrue(probes.isNotEmpty())
      for (probe in probes) assertEquals((probe.parent as View).visibility == View.VISIBLE, probe.shown)
    }
    onMain {
      assertTrue(list.visibleCells.isNotEmpty())
      assertProbesFollowCells()
      list.scrollTo(0, 6000)
    }
    instrumentation.waitForIdleSync()
    onMain {
      assertTrue(probes.any { (it.parent as View).visibility != View.VISIBLE })
      assertProbesFollowCells()
    }
  }

  @Test fun a_list_put_back_in_its_window_shows_the_rows_it_showed() = fixture { root, list, _ ->
    lateinit var before: ShadowListKitAnchorState
    onMain {
      list.scrollTo(0, 6030)
      before = requireNotNull(list.anchorState)
      root.removeView(list)
      root.addView(list, FrameLayout.LayoutParams(300, 600))
    }
    instrumentation.waitForIdleSync()
    onMain { list.invalidateFrame() }
    instrumentation.waitForIdleSync()
    onMain {
      val after = requireNotNull(list.anchorState)
      assertEquals("row100", before.key)
      assertEquals(before.key, after.key)
      assertTrue(abs(before.offset - after.offset) < 1f)
    }
  }
}
