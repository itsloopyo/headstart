// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

package uht.java;

/**
 * The matrices an eye is drawn with: sixteen numbers, column by column, as JOML hands them out. View space looks down -z
 * with x to the right and y up, which OpenXR's axes are too.
 */
final class EyeMath {
    private static final double MOST_ASIDE = 0.2;

    /** 1 + 2 cos of the angle between two rotations, of a view matrix each. */
    static double along(float[] a, float[] b) {
        double sum = 0;
        for (int column = 0; column < 3; column++) for (int row = 0; row < 3; row++) sum += a[column * 4 + row] * b[column * 4 + row];
        return sum;
    }

    private EyeMath() {
    }

    static float[] product(float[] a, float[] b) {
        float[] out = new float[16];
        for (int column = 0; column < 4; column++) {
            for (int row = 0; row < 4; row++) {
                double sum = 0;
                for (int k = 0; k < 4; k++) sum += (double) a[k * 4 + row] * b[column * 4 + k];
                out[column * 4 + row] = (float) sum;
            }
        }
        return out;
    }

    static float[] moved(double x, double y, double z) {
        return new float[] {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, (float) x, (float) y, (float) z, 1};
    }

    /** What takes view space of the head to that of an eye, which is at `eye`[at..at+2] and turned by [at+3..at+6], x y z w. */
    static float[] toEye(double[] eye, int at) {
        return product(turnedBack(eye, at), moved(-eye[at], -eye[at + 1], -eye[at + 2]));
    }

    /** The eye's turn alone: what lies far off, or is to stay where the player looks. */
    static float[] turnedBack(double[] eye, int at) {
        float[] out = new float[16];
        for (int axis = 0; axis < 3; axis++) {
            double[] v = Minecraft.rotate(-eye[at + 3], -eye[at + 4], -eye[at + 5], eye[at + 6], axis == 0 ? 1 : 0, axis == 1 ? 1 : 0, axis == 2 ? 1 : 0);
            for (int row = 0; row < 3; row++) out[axis * 4 + row] = (float) v[row];
        }
        out[15] = 1;
        return out;
    }

    /** `game`, with the near and far it has, for a picture that reaches this far to each side one unit ahead. */
    static float[] lens(float[] game, double left, double right, double up, double down) {
        float[] out = game.clone();
        out[0] = (float) (2 / (right - left));
        out[4] = 0;
        out[8] = (float) ((right + left) / (right - left));
        out[1] = 0;
        out[5] = (float) (2 / (up - down));
        out[9] = (float) ((up + down) / (up - down));
        out[12] = out[13] = 0;
        return out;
    }

    /** How far to either side and up or down, one unit ahead of the head, the `count` eyes from `at` see between them. */
    static double[] reach(double[] eyes, int at, int count) {
        double across = 0, tall = 0;
        for (int eye = 0; eye < count; eye++) {
            int e = at + eye * Eyes.EYE_COUNT;
            for (int corner = 0; corner < 4; corner++) {
                double x = eyes[e + ((corner & 1) == 0 ? 7 : 8)], y = eyes[e + ((corner & 2) == 0 ? 9 : 10)];
                double[] v = Minecraft.rotate(eyes[e + 3], eyes[e + 4], eyes[e + 5], eyes[e + 6], x, y, -1);
                // Beyond that a flat picture has no end. Only a spyglass a player has turned away from is there.
                if (v[2] > -MOST_ASIDE * Math.hypot(v[0], v[1])) continue;
                across = Math.max(across, Math.abs(v[0] / v[2]));
                tall = Math.max(tall, Math.abs(v[1] / v[2]));
            }
        }
        return new double[] {across, tall};
    }
}
