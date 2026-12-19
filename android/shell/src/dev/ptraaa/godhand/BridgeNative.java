package dev.ptraaa.godhand;

// Safe JNI bridge to gameplay enhancements compiled into libpcsx2gs.so:
//   - SPU2 Gaussian interpolation, reverb, and soft-limited clean mixer
//   - DualShock 2 rumble -> Android phone / controller haptics
//   - Instant Quick Save / Quick Load (exposing libgodhand's savestate engine)
//   - Live Vulkan visual options (resolution, anisotropy, CAS, FXAA, vibrant)
//   - Live contextual reaction-prompt indicator for the USE button
public final class BridgeNative {
    private BridgeNative() {
    }

    public static void configure(String quickStatePath, int anisotropy, int casMode,
                                 int casSharpness, boolean fxaa, boolean vibrant,
                                 boolean cleanAudio, boolean reverb) {
        try {
            nativeConfigure(quickStatePath, anisotropy, casMode, casSharpness,
                    fxaa, vibrant, cleanAudio, reverb);
        } catch (Throwable ignored) {
        }
    }

    public static void applyVisuals(float scale, int anisotropy, int casMode,
                                    int casSharpness, boolean fxaa, boolean vibrant) {
        try {
            nativeApplyVisuals(scale, anisotropy, casMode, casSharpness, fxaa, vibrant);
        } catch (Throwable ignored) {
        }
    }

    public static void setAudioOptions(boolean cleanAudio, boolean reverb) {
        try {
            nativeSetAudioOptions(cleanAudio, reverb);
        } catch (Throwable ignored) {
        }
    }

    public static void setSixtyFps(boolean enabled) {
        try {
            nativeSetSixtyFps(enabled);
        } catch (Throwable ignored) {
        }
    }

    public static void setIsoPath(String isoPath) {
        try {
            if (isoPath != null && !isoPath.isEmpty())
                nativeSetIsoPath(isoPath);
        } catch (Throwable ignored) {
        }
    }

    public static void setCharacterModel(int mode) {
        try {
            nativeSetCharacterModel(mode);
        } catch (Throwable ignored) {
        }
    }

    public static void setCharacterMoveset(boolean enabled) {
        try {
            nativeSetCharacterMoveset(enabled);
        } catch (Throwable ignored) {
        }
    }

    public static void triggerSummon(int action) {
        try {
            nativeTriggerSummon(action);
        } catch (Throwable ignored) {
        }
    }

    public static int getSummonStatus() {
        try {
            return nativeGetSummonStatus();
        } catch (Throwable ignored) {
            return 0;
        }
    }

    public static void cjSwitchWeapon(int modeOrDelta) {
        try {
            nativeCjSwitchWeapon(modeOrDelta);
        } catch (Throwable ignored) {
        }
    }

    public static void cjJump() {
        try {
            nativeCjJump();
        } catch (Throwable ignored) {
        }
    }

    public static void cjFire(boolean pressed) {
        try {
            nativeCjFire(pressed);
        } catch (Throwable ignored) {
        }
    }

    public static void cjReload() {
        try {
            nativeCjReload();
        } catch (Throwable ignored) {
        }
    }

    public static int[] cjGetHudState() {
        try {
            return nativeCjGetHudState();
        } catch (Throwable ignored) {
            return null;
        }
    }

    public static void cjAim(boolean active) {
        try {
            nativeCjAim(active);
        } catch (Throwable ignored) {
        }
    }

    public static void cjCycleTarget() {
        try {
            nativeCjCycleTarget();
        } catch (Throwable ignored) {
        }
    }

    public static int[] cjGetAimState() {
        try {
            return nativeCjGetAimState();
        } catch (Throwable ignored) {
            return null;
        }
    }

    public static int pollVibration() {
        try {
            return nativePollVibration();
        } catch (Throwable ignored) {
            return 0;
        }
    }

    public static boolean isPromptActive() {
        try {
            return nativeIsPromptActive();
        } catch (Throwable ignored) {
            return false;
        }
    }

    public static boolean quickSave() {
        try {
            return nativeQuickSave();
        } catch (Throwable ignored) {
            return false;
        }
    }

    public static boolean quickLoad() {
        try {
            return nativeQuickLoad();
        } catch (Throwable ignored) {
            return false;
        }
    }

    public static String getStats() {
        try {
            String s = nativeGetStats();
            return s != null ? s : "";
        } catch (Throwable ignored) {
            return "";
        }
    }

    private static native void nativeConfigure(String quickStatePath, int anisotropy, int casMode,
                                               int casSharpness, boolean fxaa, boolean vibrant,
                                               boolean cleanAudio, boolean reverb);

    private static native void nativeApplyVisuals(float scale, int anisotropy, int casMode,
                                                  int casSharpness, boolean fxaa, boolean vibrant);

    private static native void nativeSetAudioOptions(boolean cleanAudio, boolean reverb);

    private static native void nativeSetSixtyFps(boolean enabled);

    private static native void nativeSetIsoPath(String isoPath);

    private static native void nativeSetCharacterModel(int mode);

    private static native void nativeSetCharacterMoveset(boolean enabled);

    private static native void nativeTriggerSummon(int action);

    private static native int nativeGetSummonStatus();

    private static native void nativeCjSwitchWeapon(int modeOrDelta);

    private static native void nativeCjJump();

    private static native void nativeCjFire(boolean pressed);

    private static native void nativeCjReload();

    private static native int[] nativeCjGetHudState();

    private static native void nativeCjAim(boolean active);

    private static native void nativeCjCycleTarget();

    private static native int[] nativeCjGetAimState();

    private static native int nativePollVibration();

    private static native boolean nativeIsPromptActive();

    private static native boolean nativeQuickSave();

    private static native boolean nativeQuickLoad();

    private static native String nativeGetStats();
}
