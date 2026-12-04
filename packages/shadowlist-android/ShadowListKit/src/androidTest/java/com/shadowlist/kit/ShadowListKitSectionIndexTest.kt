package com.shadowlist.kit

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.view.View
import androidx.test.platform.app.InstrumentationRegistry
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class ShadowListKitSectionIndexTest {
  @Test fun software_index_updates_its_titles_color_and_trailing_edge() {
    val instrumentation = InstrumentationRegistry.getInstrumentation()
    instrumentation.runOnMainSync {
      val list = ShadowListKitListView(instrumentation.targetContext)
      list.layoutDirection = View.LAYOUT_DIRECTION_LTR
      list.layout(0, 0, 400, 640)
      val index = ShadowListKitSectionIndex(list)
      val bitmap = Bitmap.createBitmap(list.width, list.height, Bitmap.Config.ARGB_8888)
      val pixels = IntArray(list.width * list.height)
      fun paintedPixels(): List<Int> {
        bitmap.eraseColor(Color.TRANSPARENT)
        index.draw(Canvas(bitmap))
        bitmap.getPixels(pixels, 0, list.width, 0, 0, list.width, list.height)
        return pixels.indices.filter { Color.alpha(pixels[it]) > 0 }
      }

      index.titles = listOf("A", "B")
      index.color = Color.BLUE
      val blue = paintedPixels()
      assertTrue(blue.isNotEmpty())
      assertTrue(blue.all { it % list.width > list.width / 2 && Color.blue(pixels[it]) > 0 })
      assertEquals(blue, paintedPixels())

      list.layoutDirection = View.LAYOUT_DIRECTION_RTL
      if (list.layoutDirection == View.LAYOUT_DIRECTION_RTL) {
        val mirrored = paintedPixels()
        assertEquals(blue.size, mirrored.size)
        assertTrue(mirrored.all { it % list.width < list.width / 2 })
      }
      index.color = Color.RED
      index.titles = listOf("W")
      val red = paintedPixels()
      assertTrue(red.isNotEmpty())
      assertTrue(red.all { Color.red(pixels[it]) > 0 && Color.blue(pixels[it]) == 0 })
      index.titles = emptyList()
      assertTrue(paintedPixels().isEmpty())
    }
  }
}
