package io.github.wmehanna.twapkloader.window;

import java.awt.Color;
import java.awt.Graphics2D;
import java.awt.Rectangle;
import java.awt.RenderingHints;
import java.awt.Shape;
import java.awt.geom.AffineTransform;
import java.awt.image.BufferedImage;
import java.awt.image.ConvolveOp;
import java.awt.image.Kernel;

/** A soft shadow: the blurred picture of a shape. */
final class Shadow {
    private final BufferedImage image;
    private final int x;
    private final int y;

    Shadow(Shape shape, double blur, Color color) {
        float[] weights = weights(blur / 2);
        int margin = weights.length; // the filter leaves the outer pixels empty
        Rectangle bounds = shape.getBounds();
        x = bounds.x - margin;
        y = bounds.y - margin;
        BufferedImage sharp = new BufferedImage(bounds.width + 2 * margin, bounds.height + 2 * margin,
                BufferedImage.TYPE_INT_ARGB_PRE);
        Graphics2D g = sharp.createGraphics();
        g.setRenderingHint(RenderingHints.KEY_ANTIALIASING, RenderingHints.VALUE_ANTIALIAS_ON);
        g.translate(-x, -y);
        g.setColor(color);
        g.fill(shape);
        g.dispose();
        BufferedImage wide = new ConvolveOp(new Kernel(weights.length, 1, weights)).filter(sharp, null);
        image = new ConvolveOp(new Kernel(1, weights.length, weights)).filter(wide, null);
    }

    private static float[] weights(double sigma) {
        int reach = (int) Math.ceil(sigma * 3);
        float[] weights = new float[2 * reach + 1];
        float sum = 0;
        for (int i = 0; i < weights.length; i++) {
            weights[i] = (float) Math.exp(-(i - reach) * (i - reach) / (2 * sigma * sigma));
            sum += weights[i];
        }
        for (int i = 0; i < weights.length; i++) {
            weights[i] /= sum;
        }
        return weights;
    }

    void paint(Graphics2D g, double dx, double dy) {
        g.drawImage(image, AffineTransform.getTranslateInstance(x + dx, y + dy), null);
    }
}
