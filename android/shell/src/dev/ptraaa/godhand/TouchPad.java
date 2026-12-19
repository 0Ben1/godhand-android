package dev.ptraaa.godhand;

import android.content.SharedPreferences;

import java.util.HashMap;
import java.util.Map;

// Player 1's pad state, and the merge point of its three sources:
//   0: the on-screen touch overlay (TouchOverlay)
//   1: a physical gamepad (GameActivity's controller overrides)
//   2: a physical keyboard & mouse (GameActivity's KB+M overrides)
//
// Every change re-pushes the merged state through JNI into ps2_android_touch
// (runtime/ps2xRuntime/src/lib/ps2_android_touch.h), which the port reads as
// host gamepad 0 - the "SDL-0" device player 1's default controls.ini bindings
// already use.
//
// Merge rules: buttons are the OR of all three sources (any source can press,
// none can release another's press). Each stick is owned by the source that
// last pushed it firmly; when the owner centres, another still-deflected source
// takes over. Triggers take the max across all three sources.
public final class TouchPad {
    public static final int CROSS = 0;    // FaceSouth
    public static final int CIRCLE = 1;   // FaceEast
    public static final int SQUARE = 2;   // FaceWest
    public static final int TRIANGLE = 3; // FaceNorth
    public static final int SELECT = 4;   // Back
    public static final int START = 6;    // Start
    public static final int L3 = 7;       // LeftStick press
    public static final int R3 = 8;       // RightStick press
    public static final int L1 = 9;       // LeftShoulder
    public static final int R1 = 10;      // RightShoulder
    public static final int DPAD_UP = 11;
    public static final int DPAD_DOWN = 12;
    public static final int DPAD_LEFT = 13;
    public static final int DPAD_RIGHT = 14;

    private static final int SRC_TOUCH = 0;
    private static final int SRC_PAD = 1;
    private static final int SRC_KB = 2;

    // Source 0: the overlay. stickDpad is derived from its left stick.
    private static int touchButtons;
    private static int touchDpad;
    private static float touchLX, touchLY, touchRX, touchRY, touchLT, touchRT;

    // Source 1: the physical gamepad.
    // Digital trigger presses (KEYCODE_BUTTON_L2/R2 or any generic BTN_* /
    // remapped button pointed at L2/R2) are tracked separately from analog
    // trigger axes so continuous joystick MotionEvents never wipe out a held
    // digital L2/R2 button press.
    private static int padButtons;
    private static boolean padDigLT, padDigRT;
    private static float padLX, padLY, padRX, padRY, padAnalogLT, padAnalogRT;

    // Source 2: physical keyboard & mouse.
    private static int kbButtons;
    private static float kbLX, kbLY, kbRX, kbRY, kbLT, kbRT;

    // Which source last pushed each stick firmly (0 = overlay, 1 = gamepad, 2 = kb/mouse).
    private static int leftStickOwner;
    private static int rightStickOwner;

    private static boolean overlayPresent;
    private static boolean gamepadPresent;
    private static boolean kbPresent;
    private static boolean presentPushed;
    private static boolean lastPushedPresent;

    // Loaded remapping (control/key name -> target name), and overlay edit-mode gate.
    private static final Map<String, String> touchMap = new HashMap<>();
    private static final Map<String, String> padMap = new HashMap<>();
    private static boolean editing;

    private TouchPad() {
    }

    public static synchronized void loadMapping(SharedPreferences prefs) {
        touchMap.clear();
        for (String control : PadMapping.TOUCH_CONTROLS)
            touchMap.put(control, PadMapping.touchTarget(prefs, control));
        padMap.clear();
        for (String key : PadMapping.allPadKeys(prefs))
            padMap.put(key, PadMapping.padTarget(prefs, key));
    }

    public static synchronized boolean hasExplicitPadMapping(String key) {
        if (key == null)
            return false;
        String target = padMap.get(key);
        return target != null && !PadMapping.isNone(target);
    }

    public static synchronized String touchTargetFor(String control) {
        String target = touchMap.get(control);
        return target != null ? target : PadMapping.defaultTouchTarget(control);
    }

    public static synchronized String padTargetFor(String key) {
        String target = padMap.get(key);
        return target != null ? target : PadMapping.defaultPadTarget(key);
    }

    public static synchronized void setEditing(boolean on) {
        editing = on;
        if (on)
            releaseTouchLocked();
        push();
    }

    public static synchronized boolean isEditing() {
        return editing;
    }

    // ---- shared target helper ------------------------------------------

    private static void applyTargetForSource(String target, boolean down, int source) {
        if (PadMapping.isNone(target) || PadMapping.isSmartDodge(target))
            return;
        if (PadMapping.isTrigger(target)) {
            float value = down ? 1f : 0f;
            if (source == SRC_TOUCH) {
                if (PadMapping.LEFT_TRIGGER.equals(target))
                    touchLT = value;
                else
                    touchRT = value;
            } else if (source == SRC_PAD) {
                if (PadMapping.LEFT_TRIGGER.equals(target))
                    padDigLT = down;
                else
                    padDigRT = down;
            } else {
                if (PadMapping.LEFT_TRIGGER.equals(target))
                    kbLT = value;
                else
                    kbRT = value;
            }
            return;
        }
        int bit = PadMapping.targetBit(target);
        if (bit < 0)
            return;
        if (source == SRC_TOUCH) {
            if (down)
                touchButtons |= (1 << bit);
            else
                touchButtons &= ~(1 << bit);
        } else if (source == SRC_PAD) {
            if (down)
                padButtons |= (1 << bit);
            else
                padButtons &= ~(1 << bit);
        } else {
            if (down)
                kbButtons |= (1 << bit);
            else
                kbButtons &= ~(1 << bit);
        }
    }

    // ---- overlay input -------------------------------------------------

    public static synchronized void setTouchControl(String control, boolean down) {
        if (editing)
            return;
        applyTargetForSource(touchTargetFor(control), down, SRC_TOUCH);
        push();
    }

    public static synchronized void setLeftStick(float x, float y) {
        if (editing)
            return;
        touchLX = x;
        touchLY = y;
        if (Math.abs(x) > 0.25f || Math.abs(y) > 0.25f)
            leftStickOwner = SRC_TOUCH;
        // God Hand's menus move with the D-pad, so a firmly pushed touch stick
        // also presses the matching D-pad direction.
        touchDpad = 0;
        if (x > 0.55f)
            touchDpad |= 1 << DPAD_RIGHT;
        if (x < -0.55f)
            touchDpad |= 1 << DPAD_LEFT;
        if (y > 0.55f)
            touchDpad |= 1 << DPAD_DOWN;
        if (y < -0.55f)
            touchDpad |= 1 << DPAD_UP;
        push();
    }

    public static synchronized void setRightStick(float x, float y) {
        if (editing)
            return;
        touchRX = x;
        touchRY = y;
        if (Math.abs(x) > 0.25f || Math.abs(y) > 0.25f)
            rightStickOwner = SRC_TOUCH;
        push();
    }

    public static synchronized void releaseTouch() {
        releaseTouchLocked();
        push();
    }

    private static void releaseTouchLocked() {
        touchButtons = 0;
        touchDpad = 0;
        touchLX = touchLY = touchRX = touchRY = touchLT = touchRT = 0f;
    }

    // ---- physical gamepad input ----------------------------------------

    public static synchronized void applyPadTarget(String target, boolean down) {
        applyTargetForSource(target, down, SRC_PAD);
        push();
    }

    public static synchronized void routePadTrigger(String target, float value) {
        if (PadMapping.isNone(target) || PadMapping.isSmartDodge(target))
            return;
        if (PadMapping.isTrigger(target)) {
            if (PadMapping.LEFT_TRIGGER.equals(target))
                padAnalogLT = Math.max(0f, value);
            else
                padAnalogRT = Math.max(0f, value);
        } else {
            applyTargetForSource(target, value > 0.5f, SRC_PAD);
        }
        push();
    }

    public static synchronized void setPadButton(int bit, boolean down) {
        if (down)
            padButtons |= (1 << bit);
        else
            padButtons &= ~(1 << bit);
        push();
    }

    public static synchronized void setPadLeftStick(float x, float y) {
        padLX = x;
        padLY = y;
        if (Math.abs(x) > 0.25f || Math.abs(y) > 0.25f)
            leftStickOwner = SRC_PAD;
        push();
    }

    public static synchronized void setPadRightStick(float x, float y) {
        padRX = x;
        padRY = y;
        if (Math.abs(x) > 0.25f || Math.abs(y) > 0.25f)
            rightStickOwner = SRC_PAD;
        push();
    }

    // Batched update for gamepad MotionEvent.ACTION_MOVE (sticks & analog triggers).
    // Digital trigger buttons (L2/R2 or remapped BTN_*) live in padDigLT/padDigRT
    // and are combined via max() in push(), so analog axes reading 0 never clear
    // a held digital trigger button. Hat D-pad and non-trigger analog transitions
    // are routed via applyPadTarget on edges.
    public static synchronized void setPadSticksAndAnalogTriggers(float lx, float ly, float rx, float ry,
                                                                  float analogLT, float analogRT) {
        padLX = lx;
        padLY = ly;
        if (Math.abs(lx) > 0.25f || Math.abs(ly) > 0.25f)
            leftStickOwner = SRC_PAD;
        padRX = rx;
        padRY = ry;
        if (Math.abs(rx) > 0.25f || Math.abs(ry) > 0.25f)
            rightStickOwner = SRC_PAD;
        padAnalogLT = Math.max(0f, analogLT);
        padAnalogRT = Math.max(0f, analogRT);
        push();
    }

    public static synchronized void releasePad() {
        padButtons = 0;
        padDigLT = false;
        padDigRT = false;
        padLX = padLY = padRX = padRY = padAnalogLT = padAnalogRT = 0f;
        push();
    }

    // ---- physical keyboard & mouse input -------------------------------

    public static synchronized void applyKbTarget(String target, boolean down) {
        applyTargetForSource(target, down, SRC_KB);
        push();
    }

    public static synchronized void setKbLeftStick(float x, float y) {
        kbLX = x;
        kbLY = y;
        if (Math.abs(x) > 0.05f || Math.abs(y) > 0.05f)
            leftStickOwner = SRC_KB;
        push();
    }

    public static synchronized void setKbRightStick(float x, float y) {
        kbRX = x;
        kbRY = y;
        if (Math.abs(x) > 0.05f || Math.abs(y) > 0.05f)
            rightStickOwner = SRC_KB;
        push();
    }

    public static synchronized void releaseKb() {
        kbButtons = 0;
        kbLX = kbLY = kbRX = kbRY = kbLT = kbRT = 0f;
        push();
    }

    // ---- presence --------------------------------------------------------

    public static synchronized void setOverlayPresent(boolean present) {
        overlayPresent = present;
        pushPresent();
    }

    public static synchronized void setGamepadPresent(boolean present) {
        boolean wasGamepad = gamepadPresent;
        gamepadPresent = present;
        if (!present && wasGamepad) {
            padButtons = 0;
            padDigLT = false;
            padDigRT = false;
            padLX = padLY = padRX = padRY = padAnalogLT = padAnalogRT = 0f;
            push();
        }
        pushPresent();
    }

    public static synchronized void setKbPresent(boolean present) {
        boolean wasKb = kbPresent;
        kbPresent = present;
        if (!present && wasKb) {
            kbButtons = 0;
            kbLX = kbLY = kbRX = kbRY = kbLT = kbRT = 0f;
            push();
        }
        pushPresent();
    }

    private static void pushPresent() {
        final boolean now = overlayPresent || gamepadPresent || kbPresent;
        if (presentPushed && now == lastPushedPresent)
            return;
        try {
            nativeSetPresent(now);
            presentPushed = true;
            lastPushedPresent = now;
        } catch (Throwable ignored) {
            // Library not loaded yet; GameActivity re-sends after loadLibrary.
        }
    }

    // ---- merge + push ----------------------------------------------------

    private static float pick3(int owner, float v0, float v1, float v2) {
        float primary = (owner == SRC_TOUCH) ? v0 : (owner == SRC_PAD ? v1 : v2);
        if (Math.abs(primary) > 0.04f)
            return primary;
        if (Math.abs(v2) > 0.04f)
            return v2;
        if (Math.abs(v1) > 0.04f)
            return v1;
        return v0;
    }

    private static void push() {
        final float lx = pick3(leftStickOwner, touchLX, padLX, kbLX);
        final float ly = pick3(leftStickOwner, touchLY, padLY, kbLY);
        final float rx = pick3(rightStickOwner, touchRX, padRX, kbRX);
        final float ry = pick3(rightStickOwner, touchRY, padRY, kbRY);
        final float padLT = Math.max(padAnalogLT, padDigLT ? 1f : 0f);
        final float padRT = Math.max(padAnalogRT, padDigRT ? 1f : 0f);
        final float lt = Math.max(touchLT, Math.max(padLT, kbLT));
        final float rt = Math.max(touchRT, Math.max(padRT, kbRT));
        try {
            nativeSetState(touchButtons | touchDpad | padButtons | kbButtons, lx, ly, rx, ry, lt, rt);
        } catch (Throwable ignored) {
            // Library not loaded yet: the next change re-sends the full state.
        }
    }

    // ---- app lifecycle (Milestone 18) -----------------------------------

    public static void setAppSuspended(boolean suspended) {
        try {
            nativeSetSuspended(suspended);
        } catch (Throwable ignored) {
        }
    }

    public static void requestAppStop() {
        try {
            nativeRequestStop();
        } catch (Throwable ignored) {
        }
    }

    private static native void nativeSetSuspended(boolean suspended);

    private static native void nativeRequestStop();

    private static native void nativeSetPresent(boolean present);

    private static native void nativeSetState(int buttons, float leftX, float leftY, float rightX, float rightY,
                                              float leftTrigger, float rightTrigger);

    public static native String nativeFpsText();

    public static native String nativeBootFailure();
}
