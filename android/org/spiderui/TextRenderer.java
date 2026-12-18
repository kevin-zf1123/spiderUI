package org.spiderui;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Typeface;
import java.nio.charset.StandardCharsets;

/** Rasterize one label on the calling thread. No Activity or View is retained. */
public final class TextRenderer {
    private TextRenderer() {}

    public static int[] rasterize(byte[] text, float size, byte[] family) {
        String label = new String(text, StandardCharsets.UTF_8);
        Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.SUBPIXEL_TEXT_FLAG);
        if (family.length != 0) {
            paint.setTypeface(Typeface.create(new String(family, StandardCharsets.UTF_8), Typeface.NORMAL));
        }
        paint.setTextSize(size);
        paint.setColor(Color.WHITE);
        Paint.FontMetricsInt metrics = paint.getFontMetricsInt();
        int width = (int) Math.ceil(paint.measureText(label)) + 2;
        int height = metrics.descent - metrics.ascent + 2;
        if (width <= 0 || height <= 0 || (long) width * height > 4194304) {
            throw new IllegalArgumentException("Label is too large");
        }
        Bitmap bitmap = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
        try {
            new Canvas(bitmap).drawText(label, 1, 1 - metrics.ascent, paint);
            int[] result = new int[2 + width * height];
            result[0] = width;
            result[1] = height;
            bitmap.getPixels(result, 2, width, 0, 0, width, height);
            return result;
        } finally {
            bitmap.recycle();
        }
    }
}
