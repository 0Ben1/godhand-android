package dev.ptraaa.godhand;

import android.app.AlertDialog;
import android.app.NativeActivity;
import android.content.DialogInterface;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.graphics.PixelFormat;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.hardware.input.InputManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.CombinedVibration;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.os.VibratorManager;
import android.view.Choreographer;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.InputEvent;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewTreeObserver;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

// The game window. Extends the framework NativeActivity: the manifest's
// android.app.lib_name="godhand" makes it load libgodhand.so during
// super.onCreate(), whose raylib glue runs the port. onCreate prepares
// IsoHolder BEFORE super.onCreate() starts the native thread.
//
// Milestone 2b: every step is also written to godhand-boot.log from Java,
// as early as each step happens, so the log alone separates the failure
// points: this activity never entered / the ISO fd failed / the library
// load inside super.onCreate() threw / the native side never reached its
// own first line (the glue writes "JNI_OnLoad" at load time and a banner
// at main()).
//
// Milestone 3: IsoHolder.isoFilePath points at the launcher's real file
// copy of the ISO (internal files dir); the glue prefers it for --iso.
// The provider fd is still opened and held as the fallback for a run
// where the copy is somehow missing.
//
// Milestone 4: the play session's input. The touch overlay (TouchOverlay)
// hangs over the game surface and is marked present in TouchPad; a
// physical gamepad joins the same pad through the dispatchKeyEvent /
// onGenericMotionEvent overrides below, merged in TouchPad.
//
// Milestone 5:
//   - the overlay moves OUT of the activity hierarchy into its own
//     WindowManager window. In the hierarchy it shared the surface
//     NativeActivity takes for the native renderer, so the game's
//     presents overwrote its draws and it was invisible on device.
//     Its own window is composited above the game by the system.
//   - the owner's launcher settings are read from SharedPreferences:
//     scale / thread policy / vsync (and, since Milestone 7, disc
//     prefetch) go into IsoHolder for the glue;
//     opacity, button size and the FPS toggle shape the overlay; the
//     remapping is loaded into TouchPad (loadMapping) and the gamepad
//     path below resolves every key through it.
//   - a handler polls the native FPS text (~2x/second) into the
//     overlay's FPS label while the activity is resumed.
public class GameActivity extends NativeActivity {
    private static final class PadAxisProfile {
        final int rxAxis;
        final int ryAxis;
        final boolean hasLTrigger;
        final boolean hasBrake;
        final boolean hasRTrigger;
        final boolean hasGas;
        final boolean hasSafeThrottle;
        final boolean hasHatX;
        final boolean hasHatY;

        PadAxisProfile(int rxAxis, int ryAxis, boolean hasLTrigger, boolean hasBrake,
                       boolean hasRTrigger, boolean hasGas, boolean hasSafeThrottle,
                       boolean hasHatX, boolean hasHatY) {
            this.rxAxis = rxAxis;
            this.ryAxis = ryAxis;
            this.hasLTrigger = hasLTrigger;
            this.hasBrake = hasBrake;
            this.hasRTrigger = hasRTrigger;
            this.hasGas = hasGas;
            this.hasSafeThrottle = hasSafeThrottle;
            this.hasHatX = hasHatX;
            this.hasHatY = hasHatY;
        }
    }

    private int loggedGamepadDeviceId = Integer.MIN_VALUE;
    private int padUnmappedLogCount;
    private boolean padKeyLT;
    private boolean padKeyRT;
    private boolean padAxisLtHeld;
    private boolean padAxisRtHeld;
    private float padAxisLT;
    private float padAxisRT;
    private boolean padHatLeft;
    private boolean padHatRight;
    private boolean padHatUp;
    private boolean padHatDown;
    private long lastPadSmartDodgeMs;
    private final Map<Integer, PadAxisProfile> padAxisProfiles = new HashMap<>();
    private int padSmartDodgeGen;
    private float padSmartDodgeX;
    private float padSmartDodgeY;
    private long padSmartDodgeUntilMs;
    // Physical gamepad double-tap forward sprint assist (handles 60 FPS halved
    // double-tap window and Xbox analog spring snapback past center).
    private float livePadLX;
    private float livePadLY;
    // 0 = idle, 1 = tap1 held forward, 2 = released awaiting tap2, 3 = pulsing sprint, 4 = latched until release
    private int padDashState;
    private int padDashGen;
    private float padDashPulseY;
    private long padTap1PressMs;
    private long padTap1ReleaseMs;

    // Configurable input settings (loaded from SharedPreferences, updated live from Quick Menu).
    private Map<Integer, String> kbCodeToAction = new HashMap<>();
    private String mouseMode = InputBindings.MOUSE_MODE_TURN;
    private String mouseSens = "med";
    private boolean mouseInvertX = false;
    private float padDeadzone = 0.15f;
    private boolean padSwapSticks = false;
    private boolean padSprintAssist = true;

    // Keyboard & mouse live state.
    private boolean kbMouseLogged;
    private boolean kbMouseSeen;
    private boolean kbUp;
    private boolean kbDown;
    private boolean kbLeft;
    private boolean kbRight;
    private boolean kbSprintHeld;
    private boolean kbDodgeUp;
    private boolean kbDodgeDown;
    private boolean kbDodgeLeft;
    private boolean kbDodgeRight;
    private int kbDashState;
    private int kbDashGen;
    private float kbDashPulseY;
    private long kbTap1ReleaseMs;
    private int kbDodgeFlickGen;
    private boolean kbDodgeFlickActive;
    private int kbWheelUpGen;
    private int kbWheelDownGen;
    private int lastMouseButtonState;
    private boolean hasLastUncapturedMouse;
    private float lastUncapturedMouseX;
    private float lastUncapturedMouseY;
    private boolean mouseCaptureLogged;
    private long lastCaptureRequestMs;
    private float mouseTurnX;
    private float mousePendingDx;
    private float mouseSmoothVel;
    private long lastMouseMoveMs;
    private long lastMouseFrameNs;
    private boolean mouseTurnLoopActive;
    private float mouseDodgeAccX;
    private float mouseDodgeAccY;
    private long lastMouseDodgeMoveMs;
    private long lastMouseDodgeFireMs;

    private InputManager inputManager;
    private InputManager.InputDeviceListener inputDeviceListener;

    private WindowManager windowManager;
    private TouchOverlay overlay;
    private boolean fpsOn;
    private boolean bootFailureShown;
    private boolean hapticsEnabled = true;
    private boolean autoHidePadEnabled = true;
    private int currentCharModel = 0;
    private boolean padThumbRHeld = false;
    private boolean quickMenuOpen = false;
    private AlertDialog quickMenuDialog;
    private AlertDialog configDialog;
    private AlertDialog captureDialog;
    private int activeGamepadDeviceId = -1;
    private int lastVibPacked = 0;
    private long lastVibPulseMs = 0;
    private Vibrator phoneVibrator;
    private final Handler fpsHandler = new Handler(Looper.getMainLooper());
    private final Runnable hapticsTick = new Runnable() {
        @Override
        public void run() {
            if (!quickMenuOpen) {
                pollHapticsAndPrompt();
            }
            fpsHandler.postDelayed(this, 33);
        }
    };
    private final Runnable fpsTick = new Runnable() {
        @Override
        public void run() {
            if (overlay != null) {
                try {
                    overlay.setFpsText(TouchPad.nativeFpsText());
                } catch (Throwable ignored) {
                    // Library not loaded yet; the next tick retries.
                }
            }
            fpsHandler.postDelayed(this, 500);
        }
    };
    // m45: the boot-failure watch. The glue records why the port did not
    // start (TouchPad.nativeBootFailure); until m45 nothing on the Java
    // side ever asked, so a refused disc image (issue #3: a modded ISO
    // stopped by the boot ELF hash check) left the player staring at a
    // silent game screen. Polled on the same handler as the FPS label
    // but in BOTH modes and regardless of the FPS toggle: this is player
    // information, not a developer readout. Stops once shown.
    private final Runnable bootWatchTick = new Runnable() {
        @Override
        public void run() {
            if (bootFailureShown)
                return;
            String code = "";
            try {
                code = TouchPad.nativeBootFailure();
            } catch (Throwable ignored) {
                // Library not loaded yet; the next tick retries.
            }
            if (code != null && !code.isEmpty()) {
                bootFailureShown = true;
                BootLog.append(GameActivity.this,
                        "[shell] m45: the game did not start (" + code + ") - telling the player why");
                showBootFailure(code);
                return;
            }
            fpsHandler.postDelayed(this, 500);
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        BootLog.append(this, "GameActivity onCreate entered - preparing ISO before super.onCreate()");

        // The dirs go into IsoHolder FIRST: the glue's JNI_OnLoad reads
        // IsoHolder.logDir during the library load inside super.onCreate().
        File ext = getExternalFilesDir(null);
        IsoHolder.logDir = ext != null ? ext.getAbsolutePath() : getFilesDir().getAbsolutePath();
        IsoHolder.filesDir = getFilesDir().getAbsolutePath();

        // Milestone 5: the owner's settings, before anything native runs.
        // The glue reads the IsoHolder strings in main() and turns them
        // into the port's environment.
        SharedPreferences prefs = getSharedPreferences(LauncherActivity.PREFS, MODE_PRIVATE);
        IsoHolder.optGsScale = prefs.getString(LauncherActivity.KEY_SET_SCALE, "1");
        // m40: the app mode, read up here because m42 needs it before
        // the performance options below.
        String appMode = prefs.getString(LauncherActivity.KEY_SET_MODE, LauncherActivity.MODE_PLAYER);
        boolean developerMode = LauncherActivity.MODE_DEVELOPER.equals(appMode);
        // m42 (Pablo's rule): in Player mode the performance options
        // are ON for the player automatically - thread placement runs
        // "auto" and disc prefetch runs "on" for this game run,
        // whatever the stored toggles say. The forcing happens only
        // here, at the read site: no preference is ever written, so
        // flipping back to Developer mode restores the owner's own
        // toggle values exactly. In Developer mode the stored values
        // rule, exactly as m41.
        // Force libgodhand's ThreadPolicy thread off so libpcsx2gs's Tensor G3
        // dedicated core isolation (cpu 7 GameThread, cpu 8 VUThread) stays intact.
        IsoHolder.optThreadPolicy = "off";
        IsoHolder.optVsync = prefs.getBoolean(LauncherActivity.KEY_SET_VSYNC, false) ? "1" : "0";
        IsoHolder.optShowFps = prefs.getBoolean(LauncherActivity.KEY_SET_FPS, false) ? "on" : "off";
        // Milestone 7: disc prefetch, owner-controlled.
        // m42: forced on in Player mode, like thread placement above.
        IsoHolder.optDiscPrefetch = (!developerMode
                || prefs.getBoolean(LauncherActivity.KEY_SET_PREFETCH, true)) ? "on" : "off";
        // Milestone 10: GPU renderer, owner-controlled, default off.
        // m42: deliberately NOT forced in Player mode - it follows
        // the stored value in both modes, exactly as m41.
        // m47: the unset-preference fallback is now ON. The shipped
        // default renderer flipped from the bridge to the built-in
        // GS (the glue's compiled-in seed), and on the native path
        // this toggle is the real backend choice: on runs the ARUS
        // GPU backend, off is the explicit CPU-backend fallback.
        // Only the fallback changed - a saved owner value is read
        // back exactly as stored, as m41 did for widescreen.
        IsoHolder.optGpuRenderer = prefs.getBoolean(LauncherActivity.KEY_SET_GPU, true) ? "on" : "off";
        // Path B stage B6: widescreen 16:9, owner-controlled. Stage B7
        // made it default OFF (owner opt-in); m41 makes it default ON
        // (Pablo's order: true 16:9 is the shipped default). Only the
        // unset-preference fallback changed - a saved owner value is
        // read back exactly as stored.
        IsoHolder.optWidescreen = prefs.getBoolean(LauncherActivity.KEY_SET_WIDE, true) ? "on" : "off";
        // m40: the player's control style, handed to the overlay (the
        // app mode itself is read further up, before the performance
        // options - m42). Player mode keeps every debug/technical
        // overlay text hidden, so the FPS label stays off there even
        // if the (developer-only) FPS toggle is on.
        String controlStyle = prefs.getString(LauncherActivity.KEY_SET_CONTROL_STYLE, "a");
        fpsOn = prefs.getBoolean(LauncherActivity.KEY_SET_FPS, false);
        reloadInputConfig(prefs);
        // m42: the settings line reports the EFFECTIVE values, and in
        // Player mode marks the two values Player mode forced, so a
        // returned log never reads as "off in the launcher but on in
        // the run" without a reason. Developer mode prints the stored
        // values bare, exactly as m41.
        String playerMark = developerMode ? "" : " (player mode)";
        BootLog.append(this, "settings loaded: scale=" + IsoHolder.optGsScale
                + " threads=" + IsoHolder.optThreadPolicy + playerMark + " vsync=" + IsoHolder.optVsync
                + " fps=" + IsoHolder.optShowFps
                + " prefetch=" + IsoHolder.optDiscPrefetch + playerMark
                + " gpu=" + IsoHolder.optGpuRenderer
                + " wide=" + IsoHolder.optWidescreen
                + " mode=" + appMode
                + " controlStyle=" + controlStyle
                + " opacity=" + prefs.getString(LauncherActivity.KEY_SET_OPACITY, "high"));

        // Milestone 3: the real file copy the launcher made of the ISO.
        // The glue prefers this path; the fd opened below is fallback.
        File isoCopy = new File(getFilesDir(), LauncherActivity.ISO_COPY_NAME);
        if (isoCopy.isFile() && isoCopy.length() > 0) {
            IsoHolder.isoFilePath = isoCopy.getAbsolutePath();
            BootLog.append(this, "iso copy present: " + IsoHolder.isoFilePath + " ("
                    + isoCopy.length() + " bytes) - the port gets the real file");
        } else {
            IsoHolder.isoFilePath = "";
            BootLog.append(this, "iso copy missing - the port falls back to the picker fd");
        }

        String uriText = prefs.getString(LauncherActivity.KEY_ISO_URI, "");
        IsoHolder.isoPfd = null;
        if (!uriText.isEmpty()) {
            try {
                ParcelFileDescriptor pfd =
                        getContentResolver().openFileDescriptor(Uri.parse(uriText), "r");
                IsoHolder.isoPfd = pfd;
                BootLog.append(this, "iso fd opened: " + IsoHolder.isoFdPath());
            } catch (Throwable t) {
                IsoHolder.isoPfd = null;
                BootLog.append(this, "iso fd open FAILED: " + BootLog.stack(t));
            }
        } else {
            BootLog.append(this, "no ISO stored - booting without a disc (the port logs its no-disc line)");
        }

        // Milestone 2c: load the library through the VM FIRST.
        // NativeActivity's own load (inside super.onCreate) is a native
        // dlopen, which never calls JNI_OnLoad - on 0.2-m2b that left the
        // glue's JNI bridge unset, so main() got empty strings for the
        // log dir, files dir and ISO and the boot ran mute and disc-less.
        // System.loadLibrary runs JNI_OnLoad; super.onCreate's dlopen
        // then finds the library already loaded and just starts the
        // native thread.
        BootLog.append(this, "loading libgodhand.so via System.loadLibrary so JNI_OnLoad runs");
        try {
            System.loadLibrary("godhand");
            BootLog.append(this, "System.loadLibrary(godhand) returned - JNI_OnLoad has run");
        } catch (Throwable t) {
            BootLog.append(this, "System.loadLibrary(godhand) FAILED: " + BootLog.stack(t));
        }
        try {
            System.loadLibrary("pcsx2gs");
            BootLog.append(this, "System.loadLibrary(pcsx2gs) returned");
        } catch (Throwable t) {
            BootLog.append(this, "System.loadLibrary(pcsx2gs) FAILED: " + BootLog.stack(t));
        }

        hapticsEnabled = prefs.getBoolean(LauncherActivity.KEY_SET_HAPTICS, true);
        autoHidePadEnabled = prefs.getBoolean(LauncherActivity.KEY_SET_AUTOHIDE_PAD, true);
        initVibrator();
        configureBridgeFromPrefs(prefs);

        BootLog.append(this, "calling super.onCreate() - NativeActivity loads libgodhand.so now");
        try {
            super.onCreate(savedInstanceState);
        } catch (Throwable t) {
            BootLog.append(this, "super.onCreate() THREW (library load / native init): "
                    + BootLog.stack(t));
            throw t;
        }
        BootLog.append(this, "super.onCreate() returned - libgodhand.so loaded, native thread starting");
        // Release NativeActivity's native InputQueue hook before the window attaches
        // so Android dispatches physical gamepad/key/mouse events directly to Java's
        // dispatchKeyEvent / dispatchGenericMotionEvent instead of letting raylib's
        // AndroidInputCallback swallow them.
        getWindow().takeInputQueue(null);
        setupPointerCaptureListener();

        // Milestone 5: the overlay in its OWN window, above the game's.
        // (Milestone 4 added it into the activity hierarchy, where it
        // shared the native renderer's surface and was never visible.)
        TouchPad.setOverlayPresent(true);
        float opacityFactor = opacityFactor(prefs.getString(LauncherActivity.KEY_SET_OPACITY, "high"));
        float sizeScale = sizeScale(prefs.getString(LauncherActivity.KEY_SET_BTNSIZE, "100"));
        overlay = new TouchOverlay(this, prefs, opacityFactor, sizeScale, fpsOn, controlStyle);
        overlay.setMenuAction(this::openQuickMenu);
        overlay.setTouchWakeAction(this::releaseMouseCapture);
        overlay.setMouseEventHandler(ev -> handleMouseMotion(ev, false));
        overlay.setSummonerHudVisible(currentCharModel == 10);
        overlay.setSummonActionListener(action -> {
            BridgeNative.triggerSummon(action);
            if (hapticsEnabled)
                driveVibration(140, action == -1 ? 80 : 185);
        });
        overlay.setCjHudVisible(currentCharModel == 11);
        overlay.setCjActionListener(new TouchOverlay.CjActionListener() {
            @Override
            public void onCjSwitchWeapon(int modeOrDelta) {
                BridgeNative.cjSwitchWeapon(modeOrDelta);
                if (overlay != null)
                    overlay.updateCjHudState(BridgeNative.cjGetHudState());
                if (hapticsEnabled)
                    driveVibration(90, 60);
            }

            @Override
            public void onCjJump() {
                BridgeNative.cjJump();
                if (overlay != null)
                    overlay.updateCjHudState(BridgeNative.cjGetHudState());
                if (hapticsEnabled)
                    driveVibration(110, 95);
            }

            @Override
            public void onCjFire(boolean pressed) {
                BridgeNative.cjFire(pressed);
                if (pressed && hapticsEnabled)
                    driveVibration(150, 140);
            }

            @Override
            public void onCjReload() {
                BridgeNative.cjReload();
                if (overlay != null)
                    overlay.updateCjHudState(BridgeNative.cjGetHudState());
                if (hapticsEnabled)
                    driveVibration(80, 60);
            }

            @Override
            public void onCjAim(boolean active) {
                BridgeNative.cjAim(active);
                if (overlay != null)
                    overlay.updateCjAimState(BridgeNative.cjGetAimState());
                if (active && hapticsEnabled)
                    driveVibration(70, 50);
            }

            @Override
            public void onCjCycleTarget() {
                BridgeNative.cjCycleTarget();
                if (overlay != null)
                    overlay.updateCjAimState(BridgeNative.cjGetAimState());
                if (hapticsEnabled)
                    driveVibration(60, 45);
            }
        });
        windowManager = (WindowManager) getSystemService(WINDOW_SERVICE);
        WindowManager.LayoutParams params = new WindowManager.LayoutParams(
                WindowManager.LayoutParams.MATCH_PARENT,
                WindowManager.LayoutParams.MATCH_PARENT,
                WindowManager.LayoutParams.TYPE_APPLICATION,
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                        | WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL,
                PixelFormat.TRANSLUCENT);
        params.gravity = Gravity.TOP | Gravity.LEFT;
        try {
            windowManager.addView(overlay, params);
            BootLog.append(this, "touch overlay added (0.43-m42-playerperf) in its own window above the game surface: "
                    + "control style " + overlay.styleName() + ", mode " + appMode
                    + ", native EDIT button"
                    + (fpsOn ? ", FPS label on" : ", FPS label hidden"));
            // One layout line with every control's bounds (see TouchOverlay.describeLayout).
            overlay.getViewTreeObserver().addOnGlobalLayoutListener(
                    new ViewTreeObserver.OnGlobalLayoutListener() {
                        @Override
                        public void onGlobalLayout() {
                            overlay.getViewTreeObserver().removeOnGlobalLayoutListener(this);
                            BootLog.append(GameActivity.this,
                                    "overlay layout (0.43-m42-playerperf): " + overlay.describeLayout());
                        }
                    });
        } catch (Throwable t) {
            BootLog.append(this, "touch overlay FAILED to add: " + BootLog.stack(t));
            overlay = null;
        }
        watchInputDevices();
    }

    private static float opacityFactor(String level) {
        if ("low".equals(level))
            return 0.45f;
        if ("medium".equals(level))
            return 0.72f;
        return 1.0f; // high
    }

    private static float sizeScale(String percent) {
        try {
            return Math.max(0.5f, Math.min(1.6f, Integer.parseInt(percent) / 100f));
        } catch (Throwable ignored) {
            return 1.0f;
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        applyImmersiveFullscreen();
        // Milestone 18: wake the emulation parked by onPause.
        if (!quickMenuOpen)
            TouchPad.setAppSuspended(false);
        if (fpsOn)
            fpsHandler.post(fpsTick);
        // m45: watch for a boot failure in both modes (see bootWatchTick).
        fpsHandler.post(bootWatchTick);
        fpsHandler.post(hapticsTick);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            applyImmersiveFullscreen();
            if (!quickMenuOpen && kbMouseSeen && !InputBindings.MOUSE_MODE_OFF.equals(mouseMode)) {
                requestMouseCapture();
            }
        } else {
            releaseMouseCapture();
        }
    }

    private void applyImmersiveFullscreen() {
        try {
            android.view.View decor = getWindow().getDecorView();
            decor.setSystemUiVisibility(
                    android.view.View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                            | android.view.View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                            | android.view.View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                            | android.view.View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                            | android.view.View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                            | android.view.View.SYSTEM_UI_FLAG_FULLSCREEN);
        } catch (Throwable ignored) {
        }
    }

    @Override
    protected void onPause() {
        super.onPause();
        // Milestone 18: park the emulation while this activity is not in front.
        // Through 0.18 a backgrounded game kept executing at full pace (only the
        // frontend thread blocked), heating the phone until the whole system
        // throttled - the frame drops the owner felt outside the game.
        TouchPad.setAppSuspended(true);
        fpsHandler.removeCallbacks(fpsTick);
        fpsHandler.removeCallbacks(bootWatchTick);
        fpsHandler.removeCallbacks(hapticsTick);
        stopVibration();
        releaseMouseCapture();
        // A finger or button held across a pause never delivers its UP
        // here; drop all sources so nothing sticks into the next run.
        if (overlay != null)
            overlay.leaveEditMode();
        TouchPad.setEditing(false);
        TouchPad.releaseTouch();
        cancelPadDash();
        clearPadLocalState();
        releaseKbInputs();
        TouchPad.setGamepadPresent(false);
        TouchPad.setKbPresent(false);
    }

    private static void safeDismiss(AlertDialog d) {
        if (d != null) {
            try {
                d.dismiss();
            } catch (Throwable ignored) {
            }
        }
    }

    @Override
    protected void onDestroy() {
        stopVibration();
        stopMouseTurnLoop();
        releaseMouseCapture();
        safeDismiss(captureDialog);
        captureDialog = null;
        safeDismiss(configDialog);
        configDialog = null;
        safeDismiss(quickMenuDialog);
        quickMenuDialog = null;
        if (overlay != null && windowManager != null) {
            try {
                windowManager.removeView(overlay);
            } catch (Throwable ignored) {
            }
            overlay = null;
        }
        if (inputManager != null && inputDeviceListener != null)
            inputManager.unregisterInputDeviceListener(inputDeviceListener);
        TouchPad.setOverlayPresent(false);
        TouchPad.setGamepadPresent(false);
        TouchPad.setKbPresent(false);
        // Milestone 18: ask the runtime to stop so the frontend loop returns,
        // the port's main exits and the process can end with the activity.
        // Through 0.18 nothing stopped, and the emulation threads outlived
        // the activity inside the still-running app process.
        TouchPad.requestAppStop();
        super.onDestroy();
    }

    // m45: tell the player, in plain words, why the game did not start,
    // instead of leaving them on a silent screen. The dialog stays until
    // they dismiss it - no timer runs it away - and OK takes them back
    // to the launcher to pick another image; dismissing it instead
    // still leaves them free to leave this screen with Back. If the
    // dialog itself cannot go up, a long toast carries the same words.
    private void showBootFailure(String code) {
        final String message;
        if ("hash".equals(code)) {
            message = "This disc image is not the original release. Modded, patched or "
                    + "translated images cannot run, and neither can discs from other "
                    + "regions. Please use a clean dump of the original US disc "
                    + "(SLUS-21503).";
        } else if ("disc".equals(code)) {
            message = "This disc image is not the original US release of the game. "
                    + "Please use a clean dump of the original US disc (SLUS-21503).";
        } else if ("image".equals(code)) {
            message = "This file could not be read as a disc image. Please pick a "
                    + "complete, undamaged dump of the original US disc (SLUS-21503).";
        } else {
            message = "The game could not start. Please try another disc image. The "
                    + "boot log in the app folder says exactly what went wrong.";
        }
        try {
            new AlertDialog.Builder(this)
                    .setTitle("The game could not start")
                    .setMessage(message)
                    .setPositiveButton("OK", new DialogInterface.OnClickListener() {
                        @Override
                        public void onClick(DialogInterface dialog, int which) {
                            finish();
                        }
                    })
                    .show();
        } catch (Throwable t) {
            BootLog.append(this, "[shell] m45: failure dialog failed, using a toast instead: "
                    + BootLog.stack(t));
            Toast.makeText(this, message, Toast.LENGTH_LONG).show();
        }
    }

    // If a controller goes away mid-press its UP never arrives; clearing
    // the pad source on ANY input-device removal is the cheap cure (the
    // next event from a still-connected pad re-marks it present).
    private void watchInputDevices() {
        inputManager = (InputManager) getSystemService(INPUT_SERVICE);
        if (inputManager == null)
            return;
        inputDeviceListener = new InputManager.InputDeviceListener() {
            @Override
            public void onInputDeviceAdded(int deviceId) {
            }

            @Override
            public void onInputDeviceRemoved(int deviceId) {
                padAxisProfiles.remove(deviceId);
                if (deviceId == activeGamepadDeviceId)
                    activeGamepadDeviceId = -1;
                if (deviceId == loggedGamepadDeviceId)
                    loggedGamepadDeviceId = Integer.MIN_VALUE;
                cancelPadDash();
                clearPadLocalState();
                releaseKbInputs();
                releaseMouseCapture();
                TouchPad.setGamepadPresent(false);
                TouchPad.setKbPresent(false);
                if (overlay != null)
                    runOnUiThread(() -> overlay.setGamepadHidden(false));
            }

            @Override
            public void onInputDeviceChanged(int deviceId) {
                padAxisProfiles.remove(deviceId);
            }
        };
        inputManager.registerInputDeviceListener(inputDeviceListener, null);
    }

    // ---- configurable input state & pointer capture ----------------------

    private void reloadInputConfig(SharedPreferences prefs) {
        TouchPad.loadMapping(prefs);
        kbCodeToAction = InputBindings.loadCodeToAction(prefs);
        mouseMode = prefs.getString(InputBindings.KEY_MOUSE_MODE, InputBindings.MOUSE_MODE_TURN);
        mouseSens = prefs.getString(InputBindings.KEY_MOUSE_SENS, "med");
        mouseInvertX = prefs.getBoolean(InputBindings.KEY_MOUSE_INVERT_X, false);
        padDeadzone = InputBindings.padDeadzoneValue(prefs);
        padSwapSticks = prefs.getBoolean(InputBindings.KEY_PAD_SWAP_STICKS, false);
        padSprintAssist = prefs.getBoolean(InputBindings.KEY_PAD_SPRINT_ASSIST, true);
        if (InputBindings.MOUSE_MODE_OFF.equals(mouseMode)) {
            releaseMouseCapture();
        }
    }

    private View pointerCaptureTarget() {
        try {
            View content = findViewById(android.R.id.content);
            if (content instanceof ViewGroup && ((ViewGroup) content).getChildCount() > 0) {
                return ((ViewGroup) content).getChildAt(0);
            }
            if (content != null)
                return content;
            return getWindow().getDecorView();
        } catch (Throwable ignored) {
            return null;
        }
    }

    private void setupPointerCaptureListener() {
        if (Build.VERSION.SDK_INT < 26)
            return;
        try {
            View.OnCapturedPointerListener listener = (v, ev) -> handleMouseMotion(ev, true);
            View decor = getWindow().getDecorView();
            if (decor != null) {
                decor.setFocusable(true);
                decor.setFocusableInTouchMode(true);
                decor.setOnCapturedPointerListener(listener);
            }
            View target = pointerCaptureTarget();
            if (target != null && target != decor) {
                target.setFocusable(true);
                target.setFocusableInTouchMode(true);
                target.setOnCapturedPointerListener(listener);
            }
        } catch (Throwable ignored) {
        }
    }

    private void requestMouseCapture() {
        if (Build.VERSION.SDK_INT < 26 || quickMenuOpen || InputBindings.MOUSE_MODE_OFF.equals(mouseMode))
            return;
        if (overlay != null && overlay.isEditing())
            return;
        try {
            View target = pointerCaptureTarget();
            View decor = getWindow().getDecorView();
            if (target == null)
                target = decor;
            if (target == null || !hasWindowFocus())
                return;
            if (target.hasPointerCapture() || (decor != null && decor.hasPointerCapture()))
                return;
            long now = SystemClock.uptimeMillis();
            if (now - lastCaptureRequestMs < 250L)
                return;
            lastCaptureRequestMs = now;
            target.requestFocus();
            target.requestPointerCapture();
            hasLastUncapturedMouse = false;
        } catch (Throwable ignored) {
        }
    }

    private void releaseMouseCapture() {
        if (Build.VERSION.SDK_INT < 26)
            return;
        try {
            View target = pointerCaptureTarget();
            if (target != null && target.hasPointerCapture()) {
                target.releasePointerCapture();
            }
            View decor = getWindow().getDecorView();
            if (decor != null && decor.hasPointerCapture()) {
                decor.releasePointerCapture();
            }
        } catch (Throwable ignored) {
        }
        hasLastUncapturedMouse = false;
        lastCaptureRequestMs = 0L;
    }

    private void clearPadLocalState() {
        padKeyLT = false;
        padKeyRT = false;
        padAxisLtHeld = false;
        padAxisRtHeld = false;
        padAxisLT = 0f;
        padAxisRT = 0f;
        padHatLeft = false;
        padHatRight = false;
        padHatUp = false;
        padHatDown = false;
        padThumbRHeld = false;
        lastPadSmartDodgeMs = 0L;
        ++padSmartDodgeGen;
        padSmartDodgeUntilMs = 0L;
        padSmartDodgeX = 0f;
        padSmartDodgeY = 0f;
        livePadLX = 0f;
        livePadLY = 0f;
        TouchPad.releasePad();
    }

    private void cancelKbDash() {
        ++kbDashGen;
        kbDashState = 0;
        kbDashPulseY = 0f;
    }

    private void releaseKbInputs() {
        kbUp = kbDown = kbLeft = kbRight = kbSprintHeld = false;
        kbDodgeUp = kbDodgeDown = kbDodgeLeft = kbDodgeRight = false;
        cancelKbDash();
        ++kbDodgeFlickGen;
        kbDodgeFlickActive = false;
        ++kbWheelUpGen;
        ++kbWheelDownGen;
        lastMouseButtonState = 0;
        hasLastUncapturedMouse = false;
        stopMouseTurnLoop();
        mouseTurnX = 0f;
        mousePendingDx = 0f;
        mouseSmoothVel = 0f;
        mouseDodgeAccX = 0f;
        mouseDodgeAccY = 0f;
        TouchPad.releaseKb();
        if (currentCharModel == 11) {
            BridgeNative.cjFire(false);
            BridgeNative.cjAim(false);
        }
    }

    private static float clampF(float v, float min, float max) {
        return Math.max(min, Math.min(max, v));
    }

    // ---- physical gamepad, keyboard & mouse ------------------------------
    // Physical gamepad, keyboard, and mouse inputs all merge cleanly into
    // TouchPad alongside the on-screen touch overlay. Every physical binding
    // is configurable live from the in-game Quick Menu.

    private static boolean isGamepadSource(int source) {
        return (source & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (source & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
                || (source & InputDevice.SOURCE_DPAD) == InputDevice.SOURCE_DPAD;
    }

    private static boolean isGamepadOnlySource(int source) {
        return (source & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (source & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
    }

    // Linux input-event-codes.h ranges for joystick/gamepad/arcade buttons:
    //   256..271 (BTN_0..BTN_9 / BTN_MISC)
    //   288..303 (BTN_TRIGGER..BTN_DEAD / BTN_JOYSTICK - e.g. Microntek / DragonRise)
    //   304..319 (BTN_SOUTH..BTN_THUMBR / BTN_GAMEPAD)
    //   704..719 (BTN_TRIGGER_HAPPY1..16)
    private static boolean isGamepadScanCode(int sc) {
        return (sc >= 256 && sc <= 271)
                || (sc >= 288 && sc <= 319)
                || (sc >= 704 && sc <= 719);
    }

    private static boolean isAlphabeticKeyboard(InputEvent event) {
        InputDevice device = event.getDevice();
        return device != null && !device.isVirtual()
                && device.getKeyboardType() == InputDevice.KEYBOARD_TYPE_ALPHABETIC;
    }

    private static boolean isGamepadEvent(InputEvent event) {
        if (isGamepadSource(event.getSource()))
            return true;
        InputDevice device = event.getDevice();
        return device != null && !device.isVirtual() && isGamepadSource(device.getSources());
    }

    private static boolean isGamepadKeyEvent(KeyEvent event) {
        int keyCode = event.getKeyCode();
        int sc = event.getScanCode();
        if (KeyEvent.isGamepadButton(keyCode) || isGamepadScanCode(sc))
            return true;
        if (isGamepadOnlySource(event.getSource()))
            return true;
        InputDevice device = event.getDevice();
        if (device != null && !device.isVirtual()) {
            boolean devGamepad = isGamepadOnlySource(device.getSources());
            boolean alphaKb = device.getKeyboardType() == InputDevice.KEYBOARD_TYPE_ALPHABETIC;
            if (devGamepad && !alphaKb)
                return true;
            // Allow explicitly bound raw scanCode / exotic keyCode from non-virtual devices
            // (e.g. composite USB consumer-control interfaces).
            if (sc > 0 && TouchPad.hasExplicitPadMapping("SCAN_" + sc))
                return true;
            if (keyCode != KeyEvent.KEYCODE_UNKNOWN && !alphaKb
                    && TouchPad.hasExplicitPadMapping("KEY_" + keyCode))
                return true;
            if (!alphaKb && isGamepadSource(device.getSources()))
                return true;
        }
        if (isAlphabeticKeyboard(event))
            return false;
        return isGamepadSource(event.getSource());
    }

    private static boolean isKeyboardKeyEvent(KeyEvent event) {
        if (isGamepadKeyEvent(event))
            return false;
        if (isAlphabeticKeyboard(event))
            return true;
        return (event.getSource() & InputDevice.SOURCE_KEYBOARD) == InputDevice.SOURCE_KEYBOARD;
    }

    private void noteGamepadSeen(InputEvent event) {
        TouchPad.setGamepadPresent(true);
        int devId = event.getDeviceId();
        if (devId > 0)
            activeGamepadDeviceId = devId;
        if (autoHidePadEnabled && overlay != null)
            overlay.setGamepadHidden(true);
        if (loggedGamepadDeviceId == devId)
            return;
        loggedGamepadDeviceId = devId;
        String name = "unknown device";
        int devSources = 0;
        int vid = 0;
        int pid = 0;
        String detectedInfo = "unknown";
        String axisInfo = "";
        InputDevice device = event.getDevice();
        if (device != null) {
            if (device.getName() != null && !device.getName().isEmpty())
                name = device.getName();
            devSources = device.getSources();
            vid = device.getVendorId();
            pid = device.getProductId();
            PadMapping.DetectedController dc = PadMapping.classifyDevice(device);
            if (dc != null)
                detectedInfo = dc.typeLabel + " [" + dc.preset + "]";
            PadAxisProfile prof = axisProfileFor(device);
            axisInfo = " rx=" + MotionEvent.axisToString(prof.rxAxis)
                    + " ry=" + MotionEvent.axisToString(prof.ryAxis)
                    + " lt=" + (prof.hasLTrigger || prof.hasBrake)
                    + " rt=" + (prof.hasRTrigger || prof.hasGas || prof.hasSafeThrottle)
                    + " hat=" + (prof.hasHatX || prof.hasHatY);
        }
        BootLog.append(this, "gamepad input seen: " + name
                + String.format(Locale.US, " (id=%d vid=0x%04x pid=0x%04x evSrc=0x%x devSrc=0x%x type=%s%s)",
                        devId, vid, pid, event.getSource(), devSources, detectedInfo, axisInfo));
    }

    private void noteKbMouseSeen(InputEvent event) {
        kbMouseSeen = true;
        TouchPad.setKbPresent(true);
        if (autoHidePadEnabled && overlay != null)
            overlay.setGamepadHidden(true);
        if (kbMouseLogged)
            return;
        kbMouseLogged = true;
        String name = "unknown device";
        int devSources = 0;
        InputDevice device = event != null ? event.getDevice() : null;
        if (device != null) {
            if (device.getName() != null && !device.getName().isEmpty())
                name = device.getName();
            devSources = device.getSources();
        }
        BootLog.append(this, "keyboard/mouse input seen: " + name
                + " (evSrc=0x" + Integer.toHexString(event != null ? event.getSource() : 0)
                + " devSrc=0x" + Integer.toHexString(devSources) + ")");
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent ev) {
        if (TouchOverlay.isMouseEvent(ev)) {
            if (handleMouseMotion(ev, false))
                return true;
        } else if (ev.getActionMasked() == MotionEvent.ACTION_DOWN) {
            releaseMouseCapture();
            if (overlay != null)
                overlay.setGamepadHidden(false);
        }
        return super.dispatchTouchEvent(ev);
    }

    private void firePadSmartDodge() {
        long now = SystemClock.uptimeMillis();
        if (now - lastPadSmartDodgeMs < 110L)
            return;
        lastPadSmartDodgeMs = now;
        float x = livePadLX;
        float y = livePadLY;
        float fx, fy;
        if (Math.hypot(x, y) < 0.35f) {
            fx = 0f;
            fy = 1f; // neutral -> Backflip
        } else if (Math.abs(x) >= Math.abs(y)) {
            fx = Math.signum(x);
            fy = 0f;
        } else {
            fx = 0f;
            fy = Math.signum(y);
        }
        final int gen = ++padSmartDodgeGen;
        padSmartDodgeX = fx;
        padSmartDodgeY = fy;
        padSmartDodgeUntilMs = now + 85L;
        TouchPad.setPadRightStick(fx, fy);
        fpsHandler.postDelayed(() -> {
            if (gen == padSmartDodgeGen) {
                padSmartDodgeUntilMs = 0L;
                TouchPad.setPadRightStick(0f, 0f);
            }
        }, 85L);
    }

    private void applyPadAction(String target, boolean down) {
        if (PadMapping.isNone(target))
            return;
        if (PadMapping.isSmartDodge(target)) {
            if (down)
                firePadSmartDodge();
            return;
        }
        // Vex (Demon Summoner): route L3 / R3 through mapped targets so Vex
        // summoning works on ALL controllers (Xbox, PlayStation, Switch,
        // Generic USB BTN_11/BTN_12, and any custom button remapping).
        if (currentCharModel == 10) {
            if ("R3".equals(target)) {
                if (down) {
                    padThumbRHeld = true;
                    BridgeNative.triggerSummon(10); // Cycle demon tier IMP -> CLAW -> BRUTE
                    if (overlay != null)
                        overlay.updateSummonerStatus(BridgeNative.getSummonStatus());
                } else {
                    padThumbRHeld = false;
                }
                return;
            }
            if ("L3".equals(target)) {
                if (down) {
                    BridgeNative.triggerSummon(padThumbRHeld ? -1 : 0);
                    if (overlay != null)
                        overlay.updateSummonerStatus(BridgeNative.getSummonStatus());
                    if (hapticsEnabled)
                        driveVibration(140, padThumbRHeld ? 80 : 185);
                }
                return;
            }
        }
        // CJ (GTA San Andreas): L3 = Jump, R3 = Cycle Weapon, D-Pad Left/Right = Prev/Next Weapon
        // (D-Pad still passes through to TouchPad so menus stay 100% functional).
        if (currentCharModel == 11) {
            if ("L3".equals(target)) {
                if (down) {
                    BridgeNative.cjJump();
                    if (overlay != null)
                        overlay.updateCjHudState(BridgeNative.cjGetHudState());
                    if (hapticsEnabled)
                        driveVibration(110, 95);
                }
                return;
            }
            if ("R3".equals(target)) {
                if (down) {
                    BridgeNative.cjSwitchWeapon(-2); // Next weapon
                    if (overlay != null)
                        overlay.updateCjHudState(BridgeNative.cjGetHudState());
                    if (hapticsEnabled)
                        driveVibration(90, 60);
                }
                return;
            }
            if (down && "DPAD_LEFT".equals(target)) {
                BridgeNative.cjSwitchWeapon(-1); // Prev weapon
                if (overlay != null)
                    overlay.updateCjHudState(BridgeNative.cjGetHudState());
            } else if (down && "DPAD_RIGHT".equals(target)) {
                BridgeNative.cjSwitchWeapon(-2); // Next weapon
                if (overlay != null)
                    overlay.updateCjHudState(BridgeNative.cjGetHudState());
            }
        }
        TouchPad.applyPadTarget(target, down);
    }

    private static String padKeyNameFromScanCode(int sc) {
        if (sc >= 288 && sc <= 303)
            return "BTN_" + (sc - 288 + 1); // Linux BTN_TRIGGER..BTN_DEAD -> BTN_1..BTN_16
        if (sc >= 256 && sc <= 271)
            return "BTN_" + (sc - 256 + 1); // Linux BTN_0..BTN_9 -> BTN_1..BTN_16
        switch (sc) {
            case 304: return "A";      // BTN_SOUTH
            case 305: return "B";      // BTN_EAST
            case 306: return "C";      // BTN_C
            case 307: return "X";      // BTN_NORTH
            case 308: return "Y";      // BTN_WEST
            case 309: return "Z";      // BTN_Z
            case 310: return "L1";     // BTN_TL
            case 311: return "R1";     // BTN_TR
            case 312: return "L2";     // BTN_TL2
            case 313: return "R2";     // BTN_TR2
            case 314: return "SELECT"; // BTN_SELECT
            case 315: return "START";  // BTN_START
            case 317: return "L3";     // BTN_THUMBL
            case 318: return "R3";     // BTN_THUMBR
            default:
                return sc > 0 ? ("SCAN_" + sc) : null;
        }
    }

    // The PadMapping key for any controller button event (standard Android
    // gamepad keys, generic USB HID BUTTON_1..16 / C / Z, raw Linux evdev
    // scanCodes when keyCode is UNKNOWN, or exotic non-system keyCodes).
    private static String padKeyName(KeyEvent event) {
        if (event == null)
            return null;
        int keyCode = event.getKeyCode();
        switch (keyCode) {
            case KeyEvent.KEYCODE_BUTTON_A:
            case KeyEvent.KEYCODE_DPAD_CENTER:
                return "A";
            case KeyEvent.KEYCODE_BUTTON_B:
                return "B";
            case KeyEvent.KEYCODE_BUTTON_C:
                return "C";
            case KeyEvent.KEYCODE_BUTTON_X:
                return "X";
            case KeyEvent.KEYCODE_BUTTON_Y:
                return "Y";
            case KeyEvent.KEYCODE_BUTTON_Z:
                return "Z";
            case KeyEvent.KEYCODE_BUTTON_START:
                return "START";
            case KeyEvent.KEYCODE_BUTTON_SELECT:
            case KeyEvent.KEYCODE_BACK:
                return "SELECT";
            case KeyEvent.KEYCODE_BUTTON_L1:
                return "L1";
            case KeyEvent.KEYCODE_BUTTON_R1:
                return "R1";
            case KeyEvent.KEYCODE_BUTTON_L2:
                return "L2";
            case KeyEvent.KEYCODE_BUTTON_R2:
                return "R2";
            case KeyEvent.KEYCODE_BUTTON_THUMBL:
                return "L3";
            case KeyEvent.KEYCODE_BUTTON_THUMBR:
                return "R3";
            case KeyEvent.KEYCODE_DPAD_UP:
                return "DPAD_UP";
            case KeyEvent.KEYCODE_DPAD_DOWN:
                return "DPAD_DOWN";
            case KeyEvent.KEYCODE_DPAD_LEFT:
                return "DPAD_LEFT";
            case KeyEvent.KEYCODE_DPAD_RIGHT:
                return "DPAD_RIGHT";
            default:
                break;
        }
        if (keyCode >= KeyEvent.KEYCODE_BUTTON_1 && keyCode <= KeyEvent.KEYCODE_BUTTON_16) {
            return "BTN_" + (keyCode - KeyEvent.KEYCODE_BUTTON_1 + 1);
        }
        int sc = event.getScanCode();
        if (keyCode == KeyEvent.KEYCODE_UNKNOWN || isGamepadScanCode(sc)) {
            String fromSc = padKeyNameFromScanCode(sc);
            if (fromSc != null)
                return fromSc;
        }
        if (keyCode != KeyEvent.KEYCODE_UNKNOWN
                && keyCode != KeyEvent.KEYCODE_BUTTON_MODE
                && keyCode != KeyEvent.KEYCODE_VOLUME_UP
                && keyCode != KeyEvent.KEYCODE_VOLUME_DOWN
                && keyCode != KeyEvent.KEYCODE_VOLUME_MUTE
                && keyCode != KeyEvent.KEYCODE_POWER) {
            return "KEY_" + keyCode;
        }
        return null;
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        int keyCode = event.getKeyCode();
        if (keyCode == KeyEvent.KEYCODE_VOLUME_UP
                || keyCode == KeyEvent.KEYCODE_VOLUME_DOWN
                || keyCode == KeyEvent.KEYCODE_VOLUME_MUTE) {
            return super.dispatchKeyEvent(event);
        }
        // Android frequently synthesizes KEYCODE_BACK from SOURCE_MOUSE on right-click.
        // RMB is handled directly via MotionEvent.BUTTON_SECONDARY, so consume it here.
        if (keyCode == KeyEvent.KEYCODE_BACK
                && (event.getSource() & InputDevice.SOURCE_MOUSE) == InputDevice.SOURCE_MOUSE) {
            return true;
        }
        if (isGamepadKeyEvent(event)) {
            if (keyCode == KeyEvent.KEYCODE_BUTTON_MODE || event.getScanCode() == 316) {
                if (event.getAction() == KeyEvent.ACTION_UP)
                    openQuickMenu();
                return true;
            }
            if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() > 0)
                return true;
            String keyName = padKeyName(event);
            if (keyName == null) {
                if (event.getAction() == KeyEvent.ACTION_DOWN && padUnmappedLogCount < 12) {
                    padUnmappedLogCount++;
                    BootLog.append(this, "unmapped gamepad key: keyCode=" + keyCode
                            + " scanCode=" + event.getScanCode()
                            + " src=0x" + Integer.toHexString(event.getSource()));
                }
                return super.dispatchKeyEvent(event);
            }
            boolean isDown = event.getAction() == KeyEvent.ACTION_DOWN;
            boolean isUp = event.getAction() == KeyEvent.ACTION_UP;
            if (!isDown && !isUp)
                return true;
            if (isDown)
                noteGamepadSeen(event);
            String target = TouchPad.padTargetFor(keyName);
            // Controllers like DS4/DualSense emit both KEYCODE_BUTTON_L2/R2 AND
            // AXIS_LTRIGGER/RTRIGGER. Track digital L2/R2 state so non-trigger
            // targets (e.g. Smart Dodge or L3 Vex Summon) never double-fire.
            if (keyCode == KeyEvent.KEYCODE_BUTTON_L2) {
                padKeyLT = isDown;
                if (!PadMapping.isTrigger(target) && padAxisLtHeld)
                    return true;
            } else if (keyCode == KeyEvent.KEYCODE_BUTTON_R2) {
                padKeyRT = isDown;
                if (!PadMapping.isTrigger(target) && padAxisRtHeld)
                    return true;
            }
            applyPadAction(target, isDown);
            return true;
        }
        if (isKeyboardKeyEvent(event)) {
            if (currentCharModel == 10) {
                int summonAct = 0;
                if (keyCode == KeyEvent.KEYCODE_1) summonAct = 1;
                else if (keyCode == KeyEvent.KEYCODE_2) summonAct = 2;
                else if (keyCode == KeyEvent.KEYCODE_3) summonAct = 3;
                else if (keyCode == KeyEvent.KEYCODE_4) summonAct = -1;
                if (summonAct != 0) {
                    if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() == 0) {
                        noteKbMouseSeen(event);
                        BridgeNative.triggerSummon(summonAct);
                    }
                    return true;
                }
            }
            if (currentCharModel == 11) {
                boolean isDown = event.getAction() == KeyEvent.ACTION_DOWN;
                boolean isUp = event.getAction() == KeyEvent.ACTION_UP;
                if (keyCode >= KeyEvent.KEYCODE_1 && keyCode <= KeyEvent.KEYCODE_7) {
                    if (isDown && event.getRepeatCount() == 0) {
                        noteKbMouseSeen(event);
                        BridgeNative.cjSwitchWeapon(keyCode - KeyEvent.KEYCODE_1);
                        if (overlay != null)
                            overlay.updateCjHudState(BridgeNative.cjGetHudState());
                    }
                    return true;
                }
                if (keyCode == KeyEvent.KEYCODE_Q || keyCode == KeyEvent.KEYCODE_E) {
                    if (isDown && event.getRepeatCount() == 0) {
                        noteKbMouseSeen(event);
                        BridgeNative.cjSwitchWeapon(keyCode == KeyEvent.KEYCODE_Q ? -1 : -2);
                        if (overlay != null)
                            overlay.updateCjHudState(BridgeNative.cjGetHudState());
                    }
                    return true;
                }
                if (keyCode == KeyEvent.KEYCODE_SPACE) {
                    if (isDown && event.getRepeatCount() == 0) {
                        noteKbMouseSeen(event);
                        BridgeNative.cjJump();
                        if (overlay != null)
                            overlay.updateCjHudState(BridgeNative.cjGetHudState());
                    }
                    return true;
                }
                if (keyCode == KeyEvent.KEYCODE_F) {
                    if (isDown && event.getRepeatCount() == 0) {
                        noteKbMouseSeen(event);
                        BridgeNative.cjFire(true);
                    } else if (isUp) {
                        BridgeNative.cjFire(false);
                    }
                    return true;
                }
                if (keyCode == KeyEvent.KEYCODE_R) {
                    if (isDown && event.getRepeatCount() == 0) {
                        noteKbMouseSeen(event);
                        BridgeNative.cjReload();
                        if (overlay != null)
                            overlay.updateCjHudState(BridgeNative.cjGetHudState());
                    }
                    return true;
                }
                if (keyCode == KeyEvent.KEYCODE_C) {
                    if (isDown && event.getRepeatCount() == 0) {
                        noteKbMouseSeen(event);
                        BridgeNative.cjAim(true);
                        if (overlay != null)
                            overlay.updateCjAimState(BridgeNative.cjGetAimState());
                    } else if (isUp) {
                        BridgeNative.cjAim(false);
                        if (overlay != null)
                            overlay.updateCjAimState(BridgeNative.cjGetAimState());
                    }
                    return true;
                }
                if (keyCode == KeyEvent.KEYCODE_TAB) {
                    if (isDown && event.getRepeatCount() == 0) {
                        noteKbMouseSeen(event);
                        BridgeNative.cjCycleTarget();
                        if (overlay != null)
                            overlay.updateCjAimState(BridgeNative.cjGetAimState());
                    }
                    return true;
                }
            }
            String action = kbCodeToAction.get(keyCode);
            if (InputBindings.ACT_QUICK_MENU.equals(action)) {
                if (event.getAction() == KeyEvent.ACTION_UP)
                    openQuickMenu();
                return true;
            }
            if (keyCode == KeyEvent.KEYCODE_BACK && action == null) {
                if (event.getAction() == KeyEvent.ACTION_UP)
                    openQuickMenu();
                return true;
            }
            if (action != null) {
                if (event.getAction() == KeyEvent.ACTION_DOWN && event.getRepeatCount() > 0)
                    return true;
                boolean down = event.getAction() == KeyEvent.ACTION_DOWN;
                if (down)
                    noteKbMouseSeen(event);
                if (down || event.getAction() == KeyEvent.ACTION_UP)
                    handleKbMouseAction(action, down);
                return true;
            }
            return super.dispatchKeyEvent(event);
        }
        if (keyCode == KeyEvent.KEYCODE_BACK) {
            if (event.getAction() == KeyEvent.ACTION_UP)
                openQuickMenu();
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    // ---- Keyboard & Mouse gameplay actions -------------------------------

    private float currentKbMoveX() {
        return (kbRight ? 1f : 0f) - (kbLeft ? 1f : 0f);
    }

    private float currentKbMoveY() {
        return (kbDown ? 1f : 0f) - (kbUp ? 1f : 0f);
    }

    private float currentKbDodgeKeyX() {
        return (kbDodgeRight ? 1f : 0f) - (kbDodgeLeft ? 1f : 0f);
    }

    private float currentKbDodgeKeyY() {
        return (kbDodgeDown ? 1f : 0f) - (kbDodgeUp ? 1f : 0f);
    }

    private void pushKbLeftStick() {
        float lx = clampF(currentKbMoveX() + mouseTurnX, -1f, 1f);
        float ly = (kbDashState == 3) ? kbDashPulseY : currentKbMoveY();
        TouchPad.setKbLeftStick(lx, ly);
    }

    private void pushKbRightStickKeys() {
        if (kbDodgeFlickActive)
            return;
        TouchPad.setKbRightStick(currentKbDodgeKeyX(), currentKbDodgeKeyY());
    }

    private void flickKbRightStick(float x, float y) {
        final int gen = ++kbDodgeFlickGen;
        kbDodgeFlickActive = true;
        TouchPad.setKbRightStick(x, y);
        fpsHandler.postDelayed(() -> {
            if (gen == kbDodgeFlickGen) {
                kbDodgeFlickActive = false;
                TouchPad.setKbRightStick(currentKbDodgeKeyX(), currentKbDodgeKeyY());
            }
        }, 85L);
    }

    private void fireKbSmartDodge() {
        float x = currentKbMoveX();
        float y = currentKbMoveY();
        if (Math.hypot(x, y) < 0.35f) {
            flickKbRightStick(0f, -1f); // neutral Space -> Dodge Duck (Right Stick Up)
        } else if (Math.abs(x) >= Math.abs(y)) {
            flickKbRightStick(Math.signum(x), 0f); // A/D + Space -> Slip Left / Right
        } else {
            flickKbRightStick(0f, Math.signum(y)); // W -> Duck (-1), S + Space -> Backflip (+1)
        }
    }

    private void startKbDashPulse() {
        kbDashState = 3;
        final int gen = ++kbDashGen;
        kbDashPulseY = 0f;
        pushKbLeftStick();
        fpsHandler.postDelayed(() -> {
            if (gen == kbDashGen) {
                kbDashPulseY = -1f;
                pushKbLeftStick();
            }
        }, PAD_PULSE_PRE_MS);
        fpsHandler.postDelayed(() -> {
            if (gen == kbDashGen) {
                kbDashPulseY = 0f;
                pushKbLeftStick();
            }
        }, PAD_PULSE_PRE_MS + PAD_PULSE_HOLD_MS);
        fpsHandler.postDelayed(() -> {
            if (gen == kbDashGen) {
                kbDashPulseY = -1f;
                pushKbLeftStick();
            }
        }, PAD_PULSE_PRE_MS + PAD_PULSE_HOLD_MS + PAD_PULSE_GAP_MS);
        fpsHandler.postDelayed(() -> {
            if (gen == kbDashGen) {
                kbDashState = 4;
                pushKbLeftStick();
            }
        }, PAD_PULSE_PRE_MS + 2 * PAD_PULSE_HOLD_MS + PAD_PULSE_GAP_MS);
    }

    private void handleKbMouseCode(int code, boolean down) {
        String action = kbCodeToAction.get(code);
        if (action == null)
            return;
        if (InputBindings.ACT_QUICK_MENU.equals(action)) {
            if (!down)
                openQuickMenu();
            return;
        }
        handleKbMouseAction(action, down);
    }

    private void pulseKbMouseCode(final int code, boolean isUp) {
        final String action = kbCodeToAction.get(code);
        if (action == null)
            return;
        if (InputBindings.ACT_QUICK_MENU.equals(action)) {
            openQuickMenu();
            return;
        }
        final int gen = isUp ? ++kbWheelUpGen : ++kbWheelDownGen;
        handleKbMouseAction(action, true);
        fpsHandler.postDelayed(() -> {
            if ((isUp && gen == kbWheelUpGen) || (!isUp && gen == kbWheelDownGen)) {
                handleKbMouseAction(action, false);
            }
        }, 85L);
    }

    private void handleKbMouseAction(String action, boolean down) {
        if (action == null)
            return;
        switch (action) {
            case InputBindings.ACT_MOVE_UP: {
                boolean wasUp = kbUp;
                kbUp = down;
                long now = SystemClock.uptimeMillis();
                if (down && !wasUp) {
                    if (kbSprintHeld) {
                        startKbDashPulse();
                    } else if (kbDashState == 2 && (now - kbTap1ReleaseMs) <= PAD_TAP2_WINDOW_MS) {
                        startKbDashPulse();
                    } else {
                        kbDashState = 1;
                    }
                } else if (!down && wasUp) {
                    if (kbDashState == 1) {
                        kbDashState = 2;
                        kbTap1ReleaseMs = now;
                    } else if (kbDashState == 3 || kbDashState == 4) {
                        cancelKbDash();
                    }
                }
                pushKbLeftStick();
                return;
            }
            case InputBindings.ACT_MOVE_DOWN:
                kbDown = down;
                if (down)
                    cancelKbDash();
                pushKbLeftStick();
                return;
            case InputBindings.ACT_MOVE_LEFT:
                kbLeft = down;
                pushKbLeftStick();
                return;
            case InputBindings.ACT_MOVE_RIGHT:
                kbRight = down;
                pushKbLeftStick();
                return;
            case InputBindings.ACT_SPRINT:
                kbSprintHeld = down;
                if (down && kbUp && !kbDown && kbDashState != 3 && kbDashState != 4) {
                    startKbDashPulse();
                }
                return;
            case InputBindings.ACT_DODGE_SMART:
                if (down)
                    fireKbSmartDodge();
                return;
            case InputBindings.ACT_DODGE_UP:
                kbDodgeUp = down;
                pushKbRightStickKeys();
                return;
            case InputBindings.ACT_DODGE_DOWN:
                kbDodgeDown = down;
                pushKbRightStickKeys();
                return;
            case InputBindings.ACT_DODGE_LEFT:
                kbDodgeLeft = down;
                pushKbRightStickKeys();
                return;
            case InputBindings.ACT_DODGE_RIGHT:
                kbDodgeRight = down;
                pushKbRightStickKeys();
                return;
            default:
                // Direct PS2 button / trigger / D-pad target.
                TouchPad.applyKbTarget(action, down);
                return;
        }
    }

    // Maps horizontal mouse velocity (px/sec) into a deadzone-compensated Left Stick X
    // value matching God Hand's ~0.40 internal analog deadzone (mirroring libgodhand's
    // own mouseStick 0.40 + 0.60*u curve). Standing still starts at 0.42 so even tiny
    // mouse movements rotate smoothly instead of stalling in the deadzone; while moving
    // forward/back (radial deadzone already cleared), a 0.25 floor gives finer steering.
    private float velocityToMouseTurnX(float velPxPerSec) {
        float absVel = Math.abs(velPxPerSec);
        if (absVel < 12f)
            return 0f;
        float fullVel = InputBindings.mouseTurnFullSpeedPx(mouseSens);
        float u = Math.min(1f, absVel / fullVel);
        float curved = (float) Math.pow(u, 0.75);
        boolean movingVert = Math.abs(currentKbMoveY()) > 0.5f;
        float floor = movingVert ? 0.25f : 0.42f;
        return Math.signum(velPxPerSec) * (floor + (1f - floor) * curved);
    }

    private final Choreographer.FrameCallback mouseTurnFrameCallback = new Choreographer.FrameCallback() {
        @Override
        public void doFrame(long frameTimeNanos) {
            if (!mouseTurnLoopActive)
                return;
            float dt = (lastMouseFrameNs > 0L)
                    ? ((frameTimeNanos - lastMouseFrameNs) * 1e-9f)
                    : (1f / 60f);
            lastMouseFrameNs = frameTimeNanos;
            if (dt < 0.004f)
                dt = 0.004f;
            else if (dt > 0.050f)
                dt = 0.050f;

            float dx = mousePendingDx;
            mousePendingDx = 0f;
            long now = SystemClock.uptimeMillis();
            long idleMs = now - lastMouseMoveMs;

            if (Math.abs(dx) > 0.001f) {
                float instVel = dx / dt;
                if (instVel * mouseSmoothVel < 0f) {
                    // Instant direction reversal with zero sluggishness.
                    mouseSmoothVel = instVel;
                } else {
                    float alpha = 1f - (float) Math.exp(-dt / 0.020f);
                    mouseSmoothVel += (instVel - mouseSmoothVel) * alpha;
                }
            } else if (idleMs > 28L) {
                // Past the inter-packet gap of 60-125 Hz mice: decay smoothly to a crisp stop.
                mouseSmoothVel *= (float) Math.exp(-dt / 0.024f);
            }
            // Note: when dx==0 and idleMs <= 28 ms, hold mouseSmoothVel steady so 125 Hz
            // mouse packets on a 120 Hz screen never stutter on alternating frames.

            if (Math.abs(mouseSmoothVel) < 12f || idleMs > 95L) {
                mouseSmoothVel = 0f;
                mouseTurnX = 0f;
                mouseTurnLoopActive = false;
                lastMouseFrameNs = 0L;
                pushKbLeftStick();
                return;
            }

            mouseTurnX = velocityToMouseTurnX(mouseSmoothVel);
            pushKbLeftStick();
            Choreographer.getInstance().postFrameCallback(this);
        }
    };

    private void startMouseTurnLoop() {
        if (!mouseTurnLoopActive) {
            mouseTurnLoopActive = true;
            lastMouseFrameNs = System.nanoTime();
            Choreographer.getInstance().postFrameCallback(mouseTurnFrameCallback);
        }
    }

    private void stopMouseTurnLoop() {
        if (mouseTurnLoopActive) {
            mouseTurnLoopActive = false;
            lastMouseFrameNs = 0L;
            try {
                Choreographer.getInstance().removeFrameCallback(mouseTurnFrameCallback);
            } catch (Throwable ignored) {
            }
        }
    }

    private static final int[] MOUSE_BUTTON_BITS = {
            MotionEvent.BUTTON_PRIMARY,
            MotionEvent.BUTTON_SECONDARY,
            MotionEvent.BUTTON_TERTIARY,
            MotionEvent.BUTTON_BACK,
            MotionEvent.BUTTON_FORWARD,
    };

    private boolean handleMouseMotion(MotionEvent ev, boolean captured) {
        if (quickMenuOpen || ev == null)
            return false;
        if (!captured && !TouchOverlay.isMouseEvent(ev))
            return false;

        noteKbMouseSeen(ev);
        if (captured && !mouseCaptureLogged) {
            mouseCaptureLogged = true;
            BootLog.append(this, "mouse pointer capture active (raw relative deltas)");
        }
        final int act = ev.getActionMasked();

        // 1. Button transitions via buttonState diff (deduplicates ACTION_DOWN + ACTION_BUTTON_PRESS).
        int curButtons = ev.getButtonState();
        if (act == MotionEvent.ACTION_CANCEL) {
            curButtons = 0;
        } else if (!captured && act == MotionEvent.ACTION_DOWN && curButtons == 0) {
            // Some Android trackpads/mice report buttonState==0 on left-click DOWN.
            curButtons = MotionEvent.BUTTON_PRIMARY;
        }
        int changed = curButtons ^ lastMouseButtonState;
        if (changed != 0) {
            lastMouseButtonState = curButtons;
            for (int bit : MOUSE_BUTTON_BITS) {
                if ((changed & bit) != 0) {
                    int code = InputBindings.mouseCodeForButtonBit(bit);
                    if (code != InputBindings.CODE_NONE) {
                        handleKbMouseCode(code, (curButtons & bit) != 0);
                    }
                }
            }
        }

        // Keep uncaptured cursor baseline fresh on button down so drag-moves never jump.
        if (!captured && act == MotionEvent.ACTION_DOWN) {
            lastUncapturedMouseX = ev.getX();
            lastUncapturedMouseY = ev.getY();
            hasLastUncapturedMouse = true;
        }

        // 2. Scroll wheel.
        if (act == MotionEvent.ACTION_SCROLL) {
            float vscroll = ev.getAxisValue(MotionEvent.AXIS_VSCROLL);
            if (vscroll > 0.01f) {
                pulseKbMouseCode(InputBindings.MOUSE_WHEEL_UP, true);
            } else if (vscroll < -0.01f) {
                pulseKbMouseCode(InputBindings.MOUSE_WHEEL_DOWN, false);
            }
            return true;
        }

        // 3. Auto-capture pointer on mouse click or motion when mouse motion mode is enabled.
        if (!captured && !InputBindings.MOUSE_MODE_OFF.equals(mouseMode)
                && (act == MotionEvent.ACTION_DOWN
                || act == MotionEvent.ACTION_BUTTON_PRESS
                || act == MotionEvent.ACTION_MOVE
                || act == MotionEvent.ACTION_HOVER_MOVE)) {
            requestMouseCapture();
        }

        // 4. Relative mouse motion -> Turn (Left Stick X) or Dodge (Right Stick Flick).
        if (act == MotionEvent.ACTION_MOVE || act == MotionEvent.ACTION_HOVER_MOVE) {
            float dx;
            float dy;
            boolean relative = captured
                    || (ev.getSource() & InputDevice.SOURCE_MOUSE_RELATIVE) == InputDevice.SOURCE_MOUSE_RELATIVE;
            if (relative) {
                // Captured pointer events batch multiple hardware reports in history;
                // sum every historical delta so high-polling mice never drop motion.
                dx = 0f;
                dy = 0f;
                int hist = ev.getHistorySize();
                for (int i = 0; i < hist; i++) {
                    dx += ev.getHistoricalX(i);
                    dy += ev.getHistoricalY(i);
                }
                dx += ev.getX();
                dy += ev.getY();
            } else {
                float x = ev.getX();
                float y = ev.getY();
                if (!hasLastUncapturedMouse) {
                    lastUncapturedMouseX = x;
                    lastUncapturedMouseY = y;
                    hasLastUncapturedMouse = true;
                    return true;
                }
                dx = x - lastUncapturedMouseX;
                dy = y - lastUncapturedMouseY;
                lastUncapturedMouseX = x;
                lastUncapturedMouseY = y;
                // Ignore synthetic cursor warp jumps when uncaptured.
                if (Math.abs(dx) > 400f || Math.abs(dy) > 400f)
                    return true;
            }
            if (Math.abs(dx) < 0.01f && Math.abs(dy) < 0.01f)
                return true;

            long now = SystemClock.uptimeMillis();
            if (InputBindings.MOUSE_MODE_TURN.equals(mouseMode)) {
                float signedDx = mouseInvertX ? -dx : dx;
                if (Math.abs(signedDx) >= 0.01f) {
                    if (signedDx * mouseSmoothVel < 0f) {
                        mouseSmoothVel = 0f;
                        mousePendingDx = 0f;
                    }
                    mousePendingDx += signedDx;
                    lastMouseMoveMs = now;
                    // Push immediately on movement start for zero first-frame latency.
                    if (!mouseTurnLoopActive) {
                        float kickVel = mousePendingDx / 0.012f;
                        if (Math.abs(kickVel) >= 12f) {
                            mousePendingDx = 0f;
                            mouseSmoothVel = kickVel;
                            mouseTurnX = velocityToMouseTurnX(mouseSmoothVel);
                            pushKbLeftStick();
                            startMouseTurnLoop();
                        }
                    }
                }
            } else if (InputBindings.MOUSE_MODE_DODGE.equals(mouseMode)) {
                if ((now - lastMouseDodgeMoveMs) > 110L) {
                    mouseDodgeAccX = 0f;
                    mouseDodgeAccY = 0f;
                }
                lastMouseDodgeMoveMs = now;
                mouseDodgeAccX += (mouseInvertX ? -dx : dx);
                mouseDodgeAccY += dy;
                float thresh = InputBindings.mouseDodgeThresholdPx(mouseSens);
                if (Math.hypot(mouseDodgeAccX, mouseDodgeAccY) >= thresh
                        && (now - lastMouseDodgeFireMs) >= 120L) {
                    lastMouseDodgeFireMs = now;
                    if (Math.abs(mouseDodgeAccX) >= Math.abs(mouseDodgeAccY)) {
                        flickKbRightStick(Math.signum(mouseDodgeAccX), 0f);
                    } else {
                        flickKbRightStick(0f, Math.signum(mouseDodgeAccY));
                    }
                    mouseDodgeAccX = 0f;
                    mouseDodgeAccY = 0f;
                }
            }
        }
        return true;
    }

    private float stickAxis(float value) {
        float magnitude = Math.abs(value);
        float dz = padDeadzone;
        if (magnitude < dz)
            return 0f;
        // Rescale past the deadzone so the stick still reaches full tilt.
        return Math.signum(value) * (magnitude - dz) / Math.max(0.05f, 1f - dz);
    }

    private static final float PAD_TAP_PRESS_Y = -0.55f;
    private static final float PAD_TAP_RELEASE_Y = -0.25f;
    private static final float PAD_DASH_REARM_Y = -0.35f;
    private static final long PAD_TAP2_WINDOW_MS = 380L;
    private static final long PAD_SNAPBACK_MS = 140L;
    private static final long PAD_PULSE_PRE_MS = 55L;
    private static final long PAD_PULSE_HOLD_MS = 75L;
    private static final long PAD_PULSE_GAP_MS = 60L;

    private void cancelPadDash() {
        ++padDashGen;
        padDashState = 0;
        padDashPulseY = 0f;
    }

    private void startPadDashPulse() {
        padDashState = 3;
        final int gen = ++padDashGen;
        padDashPulseY = 0f;
        fpsHandler.postDelayed(() -> {
            if (gen == padDashGen) {
                padDashPulseY = -1f;
                TouchPad.setPadLeftStick(livePadLX, -1f);
            }
        }, PAD_PULSE_PRE_MS);
        fpsHandler.postDelayed(() -> {
            if (gen == padDashGen) {
                padDashPulseY = 0f;
                TouchPad.setPadLeftStick(livePadLX, 0f);
            }
        }, PAD_PULSE_PRE_MS + PAD_PULSE_HOLD_MS);
        fpsHandler.postDelayed(() -> {
            if (gen == padDashGen) {
                padDashPulseY = -1f;
                TouchPad.setPadLeftStick(livePadLX, -1f);
            }
        }, PAD_PULSE_PRE_MS + PAD_PULSE_HOLD_MS + PAD_PULSE_GAP_MS);
        fpsHandler.postDelayed(() -> {
            if (gen == padDashGen) {
                padDashState = 4;
                TouchPad.setPadLeftStick(livePadLX, livePadLY);
            }
        }, PAD_PULSE_PRE_MS + 2 * PAD_PULSE_HOLD_MS + PAD_PULSE_GAP_MS);
    }

    // Physical left-stick double-tap forward assist: single pushes pass raw
    // analog values untouched; a double-tap forward within 380 ms suppresses
    // brief stick spring snapback and emits a crisp 60/30 FPS-safe sprint pulse.
    private float filterPadLeftY(float lx, float ly) {
        livePadLX = lx;
        livePadLY = ly;
        if (!padSprintAssist) {
            if (padDashState != 0)
                cancelPadDash();
            return ly;
        }
        final long now = SystemClock.uptimeMillis();
        if (padDashState == 3) {
            if (ly > PAD_DASH_REARM_Y) {
                ++padDashGen;
                padDashState = 0;
                return ly;
            }
            return padDashPulseY;
        }
        if (padDashState == 4) {
            if (ly > PAD_DASH_REARM_Y) {
                padDashState = 0;
            } else {
                return ly;
            }
        }
        if (padDashState == 2) {
            final long elapsed = now - padTap1ReleaseMs;
            if (elapsed > PAD_TAP2_WINDOW_MS) {
                padDashState = 0;
            } else if (ly > 0.45f) {
                padDashState = 0;
                return ly;
            } else if (ly <= PAD_TAP_PRESS_Y && Math.abs(lx) < 0.75f) {
                startPadDashPulse();
                return padDashPulseY;
            } else if (ly > 0f && elapsed <= PAD_SNAPBACK_MS) {
                return 0f;
            } else {
                return ly;
            }
        }
        if (padDashState == 1) {
            if (ly > PAD_TAP_RELEASE_Y) {
                padDashState = 2;
                padTap1ReleaseMs = now;
                if (ly > 0f && ly <= 0.45f)
                    return 0f;
            }
            return ly;
        }
        if (ly <= PAD_TAP_PRESS_Y && Math.abs(lx) < 0.75f) {
            padDashState = 1;
            padTap1PressMs = now;
        }
        return ly;
    }

    private PadAxisProfile axisProfileFor(InputDevice dev) {
        if (dev == null) {
            return new PadAxisProfile(MotionEvent.AXIS_Z, MotionEvent.AXIS_RZ,
                    true, true, true, true, true, true, true);
        }
        int id = dev.getId();
        PadAxisProfile cached = padAxisProfiles.get(id);
        if (cached != null)
            return cached;
        boolean hasZ = dev.getMotionRange(MotionEvent.AXIS_Z) != null;
        boolean hasRZ = dev.getMotionRange(MotionEvent.AXIS_RZ) != null;
        boolean hasRX = dev.getMotionRange(MotionEvent.AXIS_RX) != null;
        boolean hasRY = dev.getMotionRange(MotionEvent.AXIS_RY) != null;
        int rxAxis;
        int ryAxis;
        if (hasZ && hasRZ) {
            rxAxis = MotionEvent.AXIS_Z;
            ryAxis = MotionEvent.AXIS_RZ;
        } else if (hasRX && hasRY) {
            rxAxis = MotionEvent.AXIS_RX;
            ryAxis = MotionEvent.AXIS_RY;
        } else if (hasZ && hasRY) {
            rxAxis = MotionEvent.AXIS_Z;
            ryAxis = MotionEvent.AXIS_RY;
        } else if (hasRX && hasRZ) {
            rxAxis = MotionEvent.AXIS_RX;
            ryAxis = MotionEvent.AXIS_RZ;
        } else {
            rxAxis = hasRX ? MotionEvent.AXIS_RX : MotionEvent.AXIS_Z;
            ryAxis = hasRY ? MotionEvent.AXIS_RY : MotionEvent.AXIS_RZ;
        }
        boolean hasLT = dev.getMotionRange(MotionEvent.AXIS_LTRIGGER) != null;
        boolean hasBrake = dev.getMotionRange(MotionEvent.AXIS_BRAKE) != null;
        boolean hasRT = dev.getMotionRange(MotionEvent.AXIS_RTRIGGER) != null;
        boolean hasGas = dev.getMotionRange(MotionEvent.AXIS_GAS) != null;
        InputDevice.MotionRange throttleRange = dev.getMotionRange(MotionEvent.AXIS_THROTTLE);
        boolean hasSafeThrottle = throttleRange != null && throttleRange.getMin() >= -0.05f;
        boolean hasHatX = dev.getMotionRange(MotionEvent.AXIS_HAT_X) != null;
        boolean hasHatY = dev.getMotionRange(MotionEvent.AXIS_HAT_Y) != null;
        PadAxisProfile prof = new PadAxisProfile(rxAxis, ryAxis,
                hasLT, hasBrake, hasRT, hasGas, hasSafeThrottle, hasHatX, hasHatY);
        padAxisProfiles.put(id, prof);
        return prof;
    }

    private static float readTriggerAxis(MotionEvent event, PadAxisProfile prof, boolean left) {
        float v = 0f;
        if (left) {
            if (prof.hasLTrigger)
                v = Math.max(v, event.getAxisValue(MotionEvent.AXIS_LTRIGGER));
            if (prof.hasBrake)
                v = Math.max(v, event.getAxisValue(MotionEvent.AXIS_BRAKE));
        } else {
            if (prof.hasRTrigger)
                v = Math.max(v, event.getAxisValue(MotionEvent.AXIS_RTRIGGER));
            if (prof.hasGas)
                v = Math.max(v, event.getAxisValue(MotionEvent.AXIS_GAS));
            if (prof.hasSafeThrottle)
                v = Math.max(v, event.getAxisValue(MotionEvent.AXIS_THROTTLE));
        }
        return clampF(v, 0f, 1f);
    }

    private boolean handleGamepadMotion(MotionEvent event) {
        if (!isGamepadEvent(event) || event.getAction() != MotionEvent.ACTION_MOVE)
            return false;
        noteGamepadSeen(event);
        final PadAxisProfile prof = axisProfileFor(event.getDevice());
        final float rawLX = stickAxis(event.getAxisValue(MotionEvent.AXIS_X));
        final float rawLY = stickAxis(event.getAxisValue(MotionEvent.AXIS_Y));
        final float rawRX = stickAxis(event.getAxisValue(prof.rxAxis));
        final float rawRY = stickAxis(event.getAxisValue(prof.ryAxis));
        final float lx = padSwapSticks ? rawRX : rawLX;
        final float ly = filterPadLeftY(lx, padSwapSticks ? rawRY : rawLY);
        final float rx = padSwapSticks ? rawLX : rawRX;
        final float ry = padSwapSticks ? rawLY : rawRY;
        final boolean keepSmartFlick = SystemClock.uptimeMillis() < padSmartDodgeUntilMs
                && Math.abs(rx) < 0.35f && Math.abs(ry) < 0.35f;
        final float outRx = keepSmartFlick ? padSmartDodgeX : rx;
        final float outRy = keepSmartFlick ? padSmartDodgeY : ry;

        padAxisLT = readTriggerAxis(event, prof, true);
        padAxisRT = readTriggerAxis(event, prof, false);
        final String ltTarget = TouchPad.padTargetFor("L2");
        final String rtTarget = TouchPad.padTargetFor("R2");

        float outAnalogLT = 0f;
        float outAnalogRT = 0f;
        if (PadMapping.LEFT_TRIGGER.equals(ltTarget)) {
            outAnalogLT = Math.max(outAnalogLT, padAxisLT);
            padAxisLtHeld = false;
        } else if (PadMapping.RIGHT_TRIGGER.equals(ltTarget)) {
            outAnalogRT = Math.max(outAnalogRT, padAxisLT);
            padAxisLtHeld = false;
        } else if (!PadMapping.isNone(ltTarget)) {
            boolean ltHeld = padAxisLtHeld ? (padAxisLT > 0.35f) : (padAxisLT > 0.5f);
            if (ltHeld != padAxisLtHeld) {
                padAxisLtHeld = ltHeld;
                if (!padKeyLT)
                    applyPadAction(ltTarget, ltHeld);
            }
        } else {
            padAxisLtHeld = false;
        }

        if (PadMapping.LEFT_TRIGGER.equals(rtTarget)) {
            outAnalogLT = Math.max(outAnalogLT, padAxisRT);
            padAxisRtHeld = false;
        } else if (PadMapping.RIGHT_TRIGGER.equals(rtTarget)) {
            outAnalogRT = Math.max(outAnalogRT, padAxisRT);
            padAxisRtHeld = false;
        } else if (!PadMapping.isNone(rtTarget)) {
            boolean rtHeld = padAxisRtHeld ? (padAxisRT > 0.35f) : (padAxisRT > 0.5f);
            if (rtHeld != padAxisRtHeld) {
                padAxisRtHeld = rtHeld;
                if (!padKeyRT)
                    applyPadAction(rtTarget, rtHeld);
            }
        } else {
            padAxisRtHeld = false;
        }

        // Route Hat D-pad transitions through PadMapping so remapped D-pad actions work cleanly.
        final float hatX = event.getAxisValue(MotionEvent.AXIS_HAT_X);
        final float hatY = event.getAxisValue(MotionEvent.AXIS_HAT_Y);
        final boolean hatL = hatX < -0.5f;
        final boolean hatR = hatX > 0.5f;
        final boolean hatU = hatY < -0.5f;
        final boolean hatD = hatY > 0.5f;
        if (hatL != padHatLeft) {
            padHatLeft = hatL;
            applyPadAction(TouchPad.padTargetFor("DPAD_LEFT"), hatL);
        }
        if (hatR != padHatRight) {
            padHatRight = hatR;
            applyPadAction(TouchPad.padTargetFor("DPAD_RIGHT"), hatR);
        }
        if (hatU != padHatUp) {
            padHatUp = hatU;
            applyPadAction(TouchPad.padTargetFor("DPAD_UP"), hatU);
        }
        if (hatD != padHatDown) {
            padHatDown = hatD;
            applyPadAction(TouchPad.padTargetFor("DPAD_DOWN"), hatD);
        }
        TouchPad.setPadSticksAndAnalogTriggers(lx, ly, outRx, outRy, outAnalogLT, outAnalogRT);
        return true;
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (TouchOverlay.isMouseEvent(event) && handleMouseMotion(event, false))
            return true;
        if (handleGamepadMotion(event))
            return true;
        return super.dispatchGenericMotionEvent(event);
    }

    @Override
    public boolean onGenericMotionEvent(MotionEvent event) {
        if (TouchOverlay.isMouseEvent(event) && handleMouseMotion(event, false))
            return true;
        if (handleGamepadMotion(event))
            return true;
        return super.onGenericMotionEvent(event);
    }

    // ---- Bridge config, Haptics / DS2 Rumble, Save States & Quick Menu ----

    private static int parseAniso(SharedPreferences prefs) {
        try {
            return Integer.parseInt(prefs.getString(LauncherActivity.KEY_SET_ANISO, "0"));
        } catch (Throwable ignored) {
            return 0;
        }
    }

    private static int parseCasMode(SharedPreferences prefs) {
        String cas = prefs.getString(LauncherActivity.KEY_SET_CAS, "off");
        return "off".equals(cas) ? 0 : 1;
    }

    private static int parseCasSharpness(SharedPreferences prefs) {
        String cas = prefs.getString(LauncherActivity.KEY_SET_CAS, "off");
        if ("low".equals(cas))
            return 25;
        if ("high".equals(cas))
            return 75;
        return "off".equals(cas) ? 0 : 48;
    }

    private static float parseScale(SharedPreferences prefs) {
        try {
            return Float.parseFloat(prefs.getString(LauncherActivity.KEY_SET_SCALE, "1"));
        } catch (Throwable ignored) {
            return 1.0f;
        }
    }

    private File statesDir() {
        File dir = new File(getFilesDir(), "states");
        if (!dir.exists())
            dir.mkdirs();
        return dir;
    }

    private File quickStateFile() {
        return new File(statesDir(), "quick.state");
    }

    private File slotStateFile(int slot) {
        return new File(statesDir(), "slot" + slot + ".state");
    }

    private void configureBridgeFromPrefs(SharedPreferences prefs) {
        String quickPath = quickStateFile().getAbsolutePath();
        int af = parseAniso(prefs);
        int casMode = parseCasMode(prefs);
        int casSharp = parseCasSharpness(prefs);
        boolean fxaa = prefs.getBoolean(LauncherActivity.KEY_SET_FXAA, false);
        boolean vibrant = prefs.getBoolean(LauncherActivity.KEY_SET_VIBRANT, false);
        boolean cleanAudio = prefs.getBoolean(LauncherActivity.KEY_SET_CLEAN_AUDIO, true);
        boolean reverb = prefs.getBoolean(LauncherActivity.KEY_SET_REVERB, true);
        boolean sixtyFps = prefs.getBoolean(LauncherActivity.KEY_SET_60FPS, false);
        int charModel = parseCharModel(prefs);
        currentCharModel = charModel;
        boolean charMoveset = prefs.getBoolean(LauncherActivity.KEY_SET_CHAR_MOVESET, false);
        BridgeNative.configure(quickPath, af, casMode, casSharp, fxaa, vibrant, cleanAudio, reverb);
        BridgeNative.setIsoPath(IsoHolder.isoFilePath);
        BridgeNative.setSixtyFps(sixtyFps);
        BridgeNative.setCharacterModel(charModel);
        BridgeNative.setCharacterMoveset(charMoveset);
        BootLog.append(this, "bridge gameplay boost configured: af=" + af + "x cas=" + casMode
                + "(" + casSharp + ") fxaa=" + fxaa + " vibrant=" + vibrant
                + " 60fps=" + sixtyFps + " charModel=" + charModel
                + " charMoveset=" + charMoveset
                + " cleanAudio=" + cleanAudio + " reverb=" + reverb + " haptics=" + hapticsEnabled);
    }

    private static int parseCharModel(SharedPreferences prefs) {
        try {
            int v = Integer.parseInt(prefs.getString(LauncherActivity.KEY_SET_CHAR_MODEL, "0"));
            return Math.max(0, Math.min(LauncherActivity.CHAR_MODEL_LABELS.length - 1, v));
        } catch (Throwable ignored) {
            return 0;
        }
    }

    private static String charModelLabel(SharedPreferences prefs) {
        return LauncherActivity.CHAR_MODEL_LABELS[parseCharModel(prefs)];
    }

    private static String charModelButtonText(SharedPreferences prefs) {
        boolean mv = prefs.getBoolean(LauncherActivity.KEY_SET_CHAR_MOVESET, false);
        return "Character Model: " + charModelLabel(prefs) + (mv ? " [Moveset]" : "") + "  \u25BE";
    }

    private void applyVisualsFromPrefs(SharedPreferences prefs) {
        BridgeNative.applyVisuals(
                parseScale(prefs),
                parseAniso(prefs),
                parseCasMode(prefs),
                parseCasSharpness(prefs),
                prefs.getBoolean(LauncherActivity.KEY_SET_FXAA, false),
                prefs.getBoolean(LauncherActivity.KEY_SET_VIBRANT, false));
    }

    private void initVibrator() {
        try {
            if (Build.VERSION.SDK_INT >= 31) {
                VibratorManager vm = (VibratorManager) getSystemService(VIBRATOR_MANAGER_SERVICE);
                if (vm != null)
                    phoneVibrator = vm.getDefaultVibrator();
            }
            if (phoneVibrator == null)
                phoneVibrator = (Vibrator) getSystemService(VIBRATOR_SERVICE);
        } catch (Throwable ignored) {
            phoneVibrator = null;
        }
    }

    private void pollHapticsAndPrompt() {
        if (overlay != null) {
            overlay.setPromptActive(BridgeNative.isPromptActive());
            if (currentCharModel == 10)
                overlay.updateSummonerStatus(BridgeNative.getSummonStatus());
            else if (currentCharModel == 11) {
                overlay.updateCjHudState(BridgeNative.cjGetHudState());
                overlay.updateCjAimState(BridgeNative.cjGetAimState());
            }
        }

        if (!hapticsEnabled) {
            if (lastVibPacked != 0)
                stopVibration();
            return;
        }
        int packed = BridgeNative.pollVibration();
        long now = System.currentTimeMillis();
        if (packed == 0) {
            if (lastVibPacked != 0)
                stopVibration();
            return;
        }
        // Refresh active rumble pulses every ~40 ms or immediately on intensity change.
        if (packed != lastVibPacked || (now - lastVibPulseMs) >= 40) {
            lastVibPacked = packed;
            lastVibPulseMs = now;
            driveVibration(packed & 0xFF, (packed >>> 8) & 0xFF);
        }
    }

    private void driveVibration(int smallMotor, int largeMotor) {
        int amp = Math.max(largeMotor, (smallMotor * 185) / 255);
        if (amp <= 0)
            return;
        int clampedAmp = Math.max(30, Math.min(255, amp));
        // Prefer physical gamepad rumble when a controller is active and supports vibration.
        if (activeGamepadDeviceId >= 0) {
            InputDevice dev = InputDevice.getDevice(activeGamepadDeviceId);
            if (dev != null) {
                try {
                    if (Build.VERSION.SDK_INT >= 31) {
                        VibratorManager vm = dev.getVibratorManager();
                        int[] ids = vm.getVibratorIds();
                        if (ids != null && ids.length > 0) {
                            vm.vibrate(CombinedVibration.createParallel(
                                    VibrationEffect.createOneShot(55, clampedAmp)));
                            return;
                        }
                    }
                    Vibrator v = dev.getVibrator();
                    if (v != null && v.hasVibrator()) {
                        v.vibrate(VibrationEffect.createOneShot(55, clampedAmp));
                        return;
                    }
                } catch (Throwable ignored) {
                }
            }
        }
        if (phoneVibrator != null && phoneVibrator.hasVibrator()) {
            try {
                phoneVibrator.vibrate(VibrationEffect.createOneShot(48, clampedAmp));
            } catch (Throwable ignored) {
            }
        }
    }

    private void stopVibration() {
        lastVibPacked = 0;
        if (activeGamepadDeviceId >= 0) {
            InputDevice dev = InputDevice.getDevice(activeGamepadDeviceId);
            if (dev != null) {
                try {
                    if (Build.VERSION.SDK_INT >= 31)
                        dev.getVibratorManager().cancel();
                    else if (dev.getVibrator() != null)
                        dev.getVibrator().cancel();
                } catch (Throwable ignored) {
                }
            }
        }
        if (phoneVibrator != null) {
            try {
                phoneVibrator.cancel();
            } catch (Throwable ignored) {
            }
        }
    }

    private static boolean copyFile(File src, File dst) {
        if (!src.isFile())
            return false;
        File tmp = new File(dst.getParentFile(), dst.getName() + ".tmp");
        try (FileInputStream in = new FileInputStream(src);
             FileOutputStream out = new FileOutputStream(tmp)) {
            byte[] buf = new byte[256 * 1024];
            int n;
            while ((n = in.read(buf)) >= 0) {
                if (n > 0)
                    out.write(buf, 0, n);
            }
            out.getFD().sync();
        } catch (Throwable t) {
            tmp.delete();
            return false;
        }
        if (dst.exists())
            dst.delete();
        return tmp.renameTo(dst);
    }

    private void triggerQuickSave(final int copyToSlot) {
        final File qf = quickStateFile();
        final long beforeMtime = qf.exists() ? qf.lastModified() : -1L;
        dismissQuickMenu();
        boolean ok = BridgeNative.quickSave();
        if (!ok) {
            Toast.makeText(this, "Save states unavailable on current renderer.", Toast.LENGTH_SHORT).show();
            return;
        }
        if (copyToSlot <= 0) {
            Toast.makeText(this, "Quick Saved", Toast.LENGTH_SHORT).show();
            return;
        }
        Toast.makeText(this, "Saving to Slot " + copyToSlot + "...", Toast.LENGTH_SHORT).show();
        final long deadline = System.currentTimeMillis() + 2500L;
        fpsHandler.postDelayed(new Runnable() {
            @Override
            public void run() {
                if (qf.isFile() && qf.length() > 0 && qf.lastModified() != beforeMtime) {
                    boolean copied = copyFile(qf, slotStateFile(copyToSlot));
                    Toast.makeText(GameActivity.this,
                            copied ? ("Saved to Slot " + copyToSlot) : ("Failed to copy Slot " + copyToSlot),
                            Toast.LENGTH_SHORT).show();
                    return;
                }
                if (System.currentTimeMillis() < deadline)
                    fpsHandler.postDelayed(this, 80);
                else
                    Toast.makeText(GameActivity.this, "Slot " + copyToSlot + " save timed out", Toast.LENGTH_SHORT).show();
            }
        }, 120);
    }

    private void triggerQuickLoad(final int fromSlot) {
        File qf = quickStateFile();
        if (fromSlot > 0) {
            File sf = slotStateFile(fromSlot);
            if (!sf.isFile() || sf.length() == 0) {
                Toast.makeText(this, "Slot " + fromSlot + " is empty", Toast.LENGTH_SHORT).show();
                return;
            }
            if (!copyFile(sf, qf)) {
                Toast.makeText(this, "Failed to read Slot " + fromSlot, Toast.LENGTH_SHORT).show();
                return;
            }
        } else if (!qf.isFile() || qf.length() == 0) {
            Toast.makeText(this, "No Quick Save found yet", Toast.LENGTH_SHORT).show();
            return;
        }
        dismissQuickMenu();
        boolean ok = BridgeNative.quickLoad();
        Toast.makeText(this,
                ok ? (fromSlot > 0 ? "Loaded Slot " + fromSlot : "Quick Loaded")
                        : "Save states unavailable on current renderer.",
                Toast.LENGTH_SHORT).show();
    }

    private String slotSummary(int slot) {
        File f = slotStateFile(slot);
        if (!f.isFile() || f.length() == 0)
            return "Empty";
        return new SimpleDateFormat("MMM d HH:mm", Locale.US).format(new Date(f.lastModified()));
    }

    private int dp(int v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }

    private Button menuBtn(String text, int bgColor, android.view.View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(text);
        b.setAllCaps(false);
        b.setTextSize(13);
        b.setTextColor(Color.WHITE);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        GradientDrawable d = new GradientDrawable();
        d.setColor(bgColor);
        d.setCornerRadius(dp(10));
        b.setBackground(d);
        b.setPadding(dp(12), dp(8), dp(12), dp(8));
        b.setOnClickListener(l);
        return b;
    }

    private TextView menuHeading(String title) {
        TextView tv = new TextView(this);
        tv.setText(title);
        tv.setTextSize(12);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(Color.rgb(255, 122, 26));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(12);
        lp.bottomMargin = dp(4);
        tv.setLayoutParams(lp);
        return tv;
    }

    private static String cycleOf(String[] arr, String cur) {
        for (int i = 0; i < arr.length; i++)
            if (arr[i].equals(cur))
                return arr[(i + 1) % arr.length];
        return arr[0];
    }

    private void dismissQuickMenu() {
        safeDismiss(captureDialog);
        captureDialog = null;
        safeDismiss(configDialog);
        configDialog = null;
        safeDismiss(quickMenuDialog);
        quickMenuDialog = null;
        quickMenuOpen = false;
        TouchPad.setAppSuspended(false);
        applyImmersiveFullscreen();
        if (kbMouseSeen && !InputBindings.MOUSE_MODE_OFF.equals(mouseMode)) {
            fpsHandler.postDelayed(this::requestMouseCapture, 60L);
        }
    }

    private void openQuickMenu() {
        if (quickMenuOpen) {
            dismissQuickMenu();
            return;
        }
        quickMenuOpen = true;
        stopVibration();
        releaseMouseCapture();
        cancelPadDash();
        clearPadLocalState();
        releaseKbInputs();
        TouchPad.releaseTouch();
        TouchPad.setAppSuspended(true);

        final SharedPreferences prefs = getSharedPreferences(LauncherActivity.PREFS, MODE_PRIVATE);
        final int colBg = Color.rgb(18, 20, 28);
        final int colRow = Color.rgb(38, 42, 54);
        final int colAccent = Color.rgb(255, 122, 26);
        final int colGreen = Color.rgb(42, 132, 72);
        final int colBlue = Color.rgb(38, 102, 178);
        final int colRed = Color.rgb(155, 42, 42);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(colBg);
        root.setPadding(dp(16), dp(14), dp(16), dp(16));

        TextView header = new TextView(this);
        header.setText("GOD HAND — QUICK MENU");
        header.setTextSize(17);
        header.setTypeface(Typeface.DEFAULT_BOLD);
        header.setTextColor(Color.WHITE);
        root.addView(header);

        // ---- Save States ----
        root.addView(menuHeading("SAVE STATES"));
        LinearLayout quickRow = new LinearLayout(this);
        quickRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams half = new LinearLayout.LayoutParams(0, dp(44), 1f);
        half.rightMargin = dp(6);
        LinearLayout.LayoutParams halfR = new LinearLayout.LayoutParams(0, dp(44), 1f);
        halfR.leftMargin = dp(6);
        Button qSave = menuBtn("Quick Save", colGreen, v -> triggerQuickSave(0));
        qSave.setLayoutParams(half);
        Button qLoad = menuBtn("Quick Load", colBlue, v -> triggerQuickLoad(0));
        qLoad.setLayoutParams(halfR);
        quickRow.addView(qSave);
        quickRow.addView(qLoad);
        root.addView(quickRow);

        for (int s = 1; s <= 3; s++) {
            final int slot = s;
            LinearLayout slotRow = new LinearLayout(this);
            slotRow.setOrientation(LinearLayout.HORIZONTAL);
            LinearLayout.LayoutParams srp = new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT, dp(40));
            srp.topMargin = dp(6);
            slotRow.setLayoutParams(srp);

            TextView label = new TextView(this);
            label.setText("Slot " + slot + "  (" + slotSummary(slot) + ")");
            label.setTextSize(12);
            label.setTextColor(Color.rgb(210, 214, 224));
            label.setGravity(Gravity.CENTER_VERTICAL);
            label.setLayoutParams(new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 1.3f));
            slotRow.addView(label);

            Button sBtn = menuBtn("Save", colRow, v -> triggerQuickSave(slot));
            LinearLayout.LayoutParams bp = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 0.7f);
            bp.leftMargin = dp(6);
            sBtn.setLayoutParams(bp);
            slotRow.addView(sBtn);

            Button lBtn = menuBtn("Load", colRow, v -> triggerQuickLoad(slot));
            lBtn.setLayoutParams(bp);
            slotRow.addView(lBtn);
            root.addView(slotRow);
        }

        // ---- Live Graphics ----
        root.addView(menuHeading("GRAPHICS (APPLIES LIVE)"));
        LinearLayout.LayoutParams rowLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, dp(42));
        rowLp.topMargin = dp(6);

        final String[] liveScales = {"1", "1.5", "2", "3"};
        final Button[] resBtn = new Button[1];
        resBtn[0] = menuBtn("Resolution: " + prefs.getString(LauncherActivity.KEY_SET_SCALE, "1") + "x", colRow, v -> {
            String next = cycleOf(liveScales, prefs.getString(LauncherActivity.KEY_SET_SCALE, "1"));
            prefs.edit().putString(LauncherActivity.KEY_SET_SCALE, next).apply();
            resBtn[0].setText("Resolution: " + next + "x");
            applyVisualsFromPrefs(prefs);
        });
        resBtn[0].setLayoutParams(rowLp);
        root.addView(resBtn[0]);

        final Button[] fps60Btn = new Button[1];
        fps60Btn[0] = menuBtn("60 FPS Mode: " + (prefs.getBoolean(LauncherActivity.KEY_SET_60FPS, false) ? "ON" : "OFF"), colRow, v -> {
            boolean next = !prefs.getBoolean(LauncherActivity.KEY_SET_60FPS, false);
            prefs.edit().putBoolean(LauncherActivity.KEY_SET_60FPS, next).apply();
            fps60Btn[0].setText("60 FPS Mode: " + (next ? "ON" : "OFF"));
            BridgeNative.setSixtyFps(next);
        });
        fps60Btn[0].setLayoutParams(rowLp);
        root.addView(fps60Btn[0]);

        final Button[] fpsOverlayBtn = new Button[1];
        fpsOverlayBtn[0] = menuBtn("FPS Counter: " + (fpsOn ? "ON" : "OFF"), colRow, v -> {
            fpsOn = !fpsOn;
            prefs.edit().putBoolean(LauncherActivity.KEY_SET_FPS, fpsOn).apply();
            IsoHolder.optShowFps = fpsOn ? "on" : "off";
            fpsOverlayBtn[0].setText("FPS Counter: " + (fpsOn ? "ON" : "OFF"));
            if (overlay != null) {
                overlay.setFpsVisible(fpsOn);
            }
            fpsHandler.removeCallbacks(fpsTick);
            if (fpsOn) {
                fpsHandler.post(fpsTick);
            }
        });
        fpsOverlayBtn[0].setLayoutParams(rowLp);
        root.addView(fpsOverlayBtn[0]);

        final Button[] charModelBtn = new Button[1];
        charModelBtn[0] = menuBtn(charModelButtonText(prefs), colBlue, v ->
                openCharacterModelDialog(prefs, charModelBtn[0]));
        charModelBtn[0].setLayoutParams(rowLp);
        root.addView(charModelBtn[0]);

        final Button[] afBtn = new Button[1];
        String curAf = prefs.getString(LauncherActivity.KEY_SET_ANISO, "0");
        afBtn[0] = menuBtn("Anisotropic Filtering: " + ("0".equals(curAf) ? "OFF" : curAf + "x"), colRow, v -> {
            String next = cycleOf(LauncherActivity.ANISO_VALUES, prefs.getString(LauncherActivity.KEY_SET_ANISO, "0"));
            prefs.edit().putString(LauncherActivity.KEY_SET_ANISO, next).apply();
            afBtn[0].setText("Anisotropic Filtering: " + ("0".equals(next) ? "OFF" : next + "x"));
            applyVisualsFromPrefs(prefs);
        });
        afBtn[0].setLayoutParams(rowLp);
        root.addView(afBtn[0]);

        final Button[] casBtn = new Button[1];
        casBtn[0] = menuBtn("CAS Sharpening: " + prefs.getString(LauncherActivity.KEY_SET_CAS, "off").toUpperCase(), colRow, v -> {
            String next = cycleOf(LauncherActivity.CAS_VALUES, prefs.getString(LauncherActivity.KEY_SET_CAS, "off"));
            prefs.edit().putString(LauncherActivity.KEY_SET_CAS, next).apply();
            casBtn[0].setText("CAS Sharpening: " + next.toUpperCase());
            applyVisualsFromPrefs(prefs);
        });
        casBtn[0].setLayoutParams(rowLp);
        root.addView(casBtn[0]);

        final Button[] fxaaBtn = new Button[1];
        fxaaBtn[0] = menuBtn("FXAA: " + (prefs.getBoolean(LauncherActivity.KEY_SET_FXAA, false) ? "ON" : "OFF"), colRow, v -> {
            boolean next = !prefs.getBoolean(LauncherActivity.KEY_SET_FXAA, false);
            prefs.edit().putBoolean(LauncherActivity.KEY_SET_FXAA, next).apply();
            fxaaBtn[0].setText("FXAA: " + (next ? "ON" : "OFF"));
            applyVisualsFromPrefs(prefs);
        });
        fxaaBtn[0].setLayoutParams(rowLp);
        root.addView(fxaaBtn[0]);

        final Button[] vibBtn = new Button[1];
        vibBtn[0] = menuBtn("Vibrant Colors: " + (prefs.getBoolean(LauncherActivity.KEY_SET_VIBRANT, false) ? "ON" : "OFF"), colRow, v -> {
            boolean next = !prefs.getBoolean(LauncherActivity.KEY_SET_VIBRANT, false);
            prefs.edit().putBoolean(LauncherActivity.KEY_SET_VIBRANT, next).apply();
            vibBtn[0].setText("Vibrant Colors: " + (next ? "ON" : "OFF"));
            applyVisualsFromPrefs(prefs);
        });
        vibBtn[0].setLayoutParams(rowLp);
        root.addView(vibBtn[0]);

        // ---- Audio & Controls ----
        root.addView(menuHeading("AUDIO, HAPTICS & CONTROLS"));

        Button kbConfigBtn = menuBtn("Configure Keyboard & Mouse...", colBlue, v -> openKbMouseConfigDialog());
        kbConfigBtn.setLayoutParams(rowLp);
        root.addView(kbConfigBtn);

        Button padConfigBtn = menuBtn("Configure Controller...", colBlue, v -> openControllerConfigDialog());
        padConfigBtn.setLayoutParams(rowLp);
        root.addView(padConfigBtn);

        final Button[] cleanBtn = new Button[1];
        cleanBtn[0] = menuBtn("Clean SPU2 Audio: " + (prefs.getBoolean(LauncherActivity.KEY_SET_CLEAN_AUDIO, true) ? "ON" : "OFF"), colRow, v -> {
            boolean next = !prefs.getBoolean(LauncherActivity.KEY_SET_CLEAN_AUDIO, true);
            prefs.edit().putBoolean(LauncherActivity.KEY_SET_CLEAN_AUDIO, next).apply();
            cleanBtn[0].setText("Clean SPU2 Audio: " + (next ? "ON" : "OFF"));
            BridgeNative.setAudioOptions(next, prefs.getBoolean(LauncherActivity.KEY_SET_REVERB, true));
        });
        cleanBtn[0].setLayoutParams(rowLp);
        root.addView(cleanBtn[0]);

        final Button[] revBtn = new Button[1];
        revBtn[0] = menuBtn("PS2 Reverb: " + (prefs.getBoolean(LauncherActivity.KEY_SET_REVERB, true) ? "ON" : "OFF"), colRow, v -> {
            boolean next = !prefs.getBoolean(LauncherActivity.KEY_SET_REVERB, true);
            prefs.edit().putBoolean(LauncherActivity.KEY_SET_REVERB, next).apply();
            revBtn[0].setText("PS2 Reverb: " + (next ? "ON" : "OFF"));
            BridgeNative.setAudioOptions(prefs.getBoolean(LauncherActivity.KEY_SET_CLEAN_AUDIO, true), next);
        });
        revBtn[0].setLayoutParams(rowLp);
        root.addView(revBtn[0]);

        final Button[] hapBtn = new Button[1];
        hapBtn[0] = menuBtn("Haptics / DS2 Rumble: " + (hapticsEnabled ? "ON" : "OFF"), colRow, v -> {
            hapticsEnabled = !hapticsEnabled;
            prefs.edit().putBoolean(LauncherActivity.KEY_SET_HAPTICS, hapticsEnabled).apply();
            hapBtn[0].setText("Haptics / DS2 Rumble: " + (hapticsEnabled ? "ON" : "OFF"));
        });
        hapBtn[0].setLayoutParams(rowLp);
        root.addView(hapBtn[0]);

        final Button[] swipeBtn = new Button[1];
        swipeBtn[0] = menuBtn("4-Way Swipe on DODGE: " + (prefs.getBoolean(LauncherActivity.KEY_SET_SWIPEDODGE, true) ? "ON" : "OFF"), colRow, v -> {
            boolean next = !prefs.getBoolean(LauncherActivity.KEY_SET_SWIPEDODGE, true);
            prefs.edit().putBoolean(LauncherActivity.KEY_SET_SWIPEDODGE, next).apply();
            swipeBtn[0].setText("4-Way Swipe on DODGE: " + (next ? "ON" : "OFF"));
            if (overlay != null)
                overlay.setSwipeDodgeEnabled(next);
        });
        swipeBtn[0].setLayoutParams(rowLp);
        root.addView(swipeBtn[0]);

        final Button[] dashBtn = new Button[1];
        dashBtn[0] = menuBtn("Auto-Dash on Full Push: " + (prefs.getBoolean(LauncherActivity.KEY_SET_AUTODASH, true) ? "ON" : "OFF"), colRow, v -> {
            boolean next = !prefs.getBoolean(LauncherActivity.KEY_SET_AUTODASH, true);
            prefs.edit().putBoolean(LauncherActivity.KEY_SET_AUTODASH, next).apply();
            dashBtn[0].setText("Auto-Dash on Full Push: " + (next ? "ON" : "OFF"));
            if (overlay != null)
                overlay.setAutoDashEnabled(next);
        });
        dashBtn[0].setLayoutParams(rowLp);
        root.addView(dashBtn[0]);

        final Button[] hideBtn = new Button[1];
        hideBtn[0] = menuBtn("Auto-Hide Touch on Pad / KB+M: " + (autoHidePadEnabled ? "ON" : "OFF"), colRow, v -> {
            autoHidePadEnabled = !autoHidePadEnabled;
            prefs.edit().putBoolean(LauncherActivity.KEY_SET_AUTOHIDE_PAD, autoHidePadEnabled).apply();
            hideBtn[0].setText("Auto-Hide Touch on Pad / KB+M: " + (autoHidePadEnabled ? "ON" : "OFF"));
            if (!autoHidePadEnabled && overlay != null)
                overlay.setGamepadHidden(false);
        });
        hideBtn[0].setLayoutParams(rowLp);
        root.addView(hideBtn[0]);

        Button editBtn = menuBtn("Edit On-Screen Button Layout", colRow, v -> {
            dismissQuickMenu();
            if (overlay != null)
                overlay.enterEditMode();
        });
        editBtn.setLayoutParams(rowLp);
        root.addView(editBtn);

        // ---- Footer Actions ----
        LinearLayout foot = new LinearLayout(this);
        foot.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams fp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, dp(46));
        fp.topMargin = dp(14);
        foot.setLayoutParams(fp);

        Button resumeBtn = menuBtn("Resume", colAccent, v -> dismissQuickMenu());
        resumeBtn.setLayoutParams(half);
        Button exitBtn = menuBtn("Exit to Launcher", colRed, v -> {
            dismissQuickMenu();
            finish();
        });
        exitBtn.setLayoutParams(halfR);
        foot.addView(resumeBtn);
        foot.addView(exitBtn);
        root.addView(foot);

        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(colBg);
        scroll.addView(root);

        quickMenuDialog = new AlertDialog.Builder(this)
                .setView(scroll)
                .setOnCancelListener(d -> {
                    quickMenuDialog = null;
                    dismissQuickMenu();
                })
                .create();
        quickMenuDialog.setOnKeyListener((d, keyCode, ev) -> {
            String act = kbCodeToAction.get(keyCode);
            if (InputBindings.ACT_QUICK_MENU.equals(act)) {
                if (ev.getAction() == KeyEvent.ACTION_UP)
                    dismissQuickMenu();
                return true;
            }
            return false;
        });
        quickMenuDialog.show();
    }

    // ---- In-Game Character Model Picker Popup ----------------------------

    private void openCharacterModelDialog(final SharedPreferences prefs, final Button parentBtn) {
        safeDismiss(configDialog);
        final int colBg = Color.rgb(18, 20, 28);
        final int colCard = Color.rgb(34, 38, 50);
        final int colCardActive = Color.rgb(46, 40, 32);
        final int colMovesetOnBg = Color.rgb(28, 54, 42);
        final int colMovesetOnStroke = Color.rgb(58, 198, 114);
        final int colAccent = Color.rgb(255, 122, 26);
        final int currentIdx = parseCharModel(prefs);

        final String[][] groups = {
                {"ORIGINAL", "0"},
                {"VEX — DEMON SUMMONER (CUSTOM MODEL + 89 ANIMS + ALLY DEMONS)", "10"},
                {"GODLY HAND MAN (CUSTOM MODEL + 52 ANIMS)", "9"},
                {"COMEDY / CITIZEN NPC (CUSTOM GAG FIGHTER)", "8"},
                {"STICKMAN (NATIVE PS2)", "1", "2", "3"},
                {"IN-GAME ENEMIES & BOSSES (FROM ISO)", "4", "5", "6", "7"},
        };
        final String[] subtitles = {
                "Default God Hand protagonist (standard moveset)",
                "Native 3D ink fighter • custom Flying Kick, Hurricane & Uppercut directional/dash moves",
                "Native 3D white fighter • custom Flying Kick, Hurricane & Uppercut directional/dash moves",
                "Native 3D cyan neon fighter • custom Flying Kick, Hurricane & Uppercut directional/dash moves",
                "1.20x demon scale • native blade combos + full \u2191/\u2193/Dash moves (grounded in cutscenes)",
                "1.20x demon scale • native claw/slam combos + full \u2191/\u2193/Dash moves (grounded in cutscenes)",
                "1.20x demon scale • horned brute + full \u2191/\u2193/Dash moves (grounded in cutscenes)",
                "1.05x Devil Hand scale • native Azel combos + full \u2191/\u2193/Dash moves",
                "In-game Stage 1 villager • 16 absurd custom gag combos, panic-slap/poke nukes & hilarious \u25CB spank/tantrum finishers!",
                "1.00x brawler scale • native PS2 mesh + live cape physics, custom punch combos, headbutt, wall-kick, & custom Roulette moves!",
                "1.00x occult summoner • live cloak physics, 89 custom moves/specials/roulettes, Phantom Counter Soul Crits & summonable Allied Demons (Imp/Claw/Brute)!",
        };
        final int[] swatchColors = {
                Color.rgb(215, 165, 95),
                Color.rgb(75, 82, 102),
                Color.rgb(235, 238, 248),
                Color.rgb(42, 224, 255),
                Color.rgb(52, 206, 98),
                Color.rgb(168, 76, 245),
                Color.rgb(228, 64, 54),
                Color.rgb(186, 132, 248),
                Color.rgb(255, 204, 48),
                Color.rgb(156, 164, 178),
                Color.rgb(220, 44, 58),
                Color.rgb(54, 198, 86),
        };

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(colBg);
        root.setPadding(dp(16), dp(14), dp(16), dp(16));

        TextView header = new TextView(this);
        header.setText("SELECT CHARACTER MODEL");
        header.setTextSize(16);
        header.setTypeface(Typeface.DEFAULT_BOLD);
        header.setTextColor(Color.WHITE);
        root.addView(header);

        TextView sub = new TextView(this);
        sub.setText("Native PS2 engine swap (gameplay & cutscenes). Tap any character to switch live.");
        sub.setTextSize(12);
        sub.setTextColor(Color.rgb(175, 182, 198));
        LinearLayout.LayoutParams subLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        subLp.topMargin = dp(4);
        sub.setLayoutParams(subLp);
        root.addView(sub);

        // ---- Moveset Toggle Card ----
        final boolean[] movesetOn = {prefs.getBoolean(LauncherActivity.KEY_SET_CHAR_MOVESET, false)};
        final LinearLayout movesetCard = new LinearLayout(this);
        movesetCard.setOrientation(LinearLayout.HORIZONTAL);
        movesetCard.setGravity(Gravity.CENTER_VERTICAL);
        movesetCard.setPadding(dp(12), dp(11), dp(12), dp(11));
        LinearLayout.LayoutParams mclp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        mclp.topMargin = dp(10);
        movesetCard.setLayoutParams(mclp);

        LinearLayout mvTextCol = new LinearLayout(this);
        mvTextCol.setOrientation(LinearLayout.VERTICAL);
        mvTextCol.setLayoutParams(new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));

        TextView mvTitle = new TextView(this);
        mvTitle.setText("Use Character Moveset & Hits");
        mvTitle.setTextSize(14);
        mvTitle.setTypeface(Typeface.DEFAULT_BOLD);
        mvTitle.setTextColor(Color.WHITE);
        mvTextCol.addView(mvTitle);

        TextView mvDesc = new TextView(this);
        mvDesc.setText("Binds every character's full combos, directional (\u2191/\u2193) & Dash attacks, plus Town Citizen's custom gag animations & \u25CB stunned/downed finishers.");
        mvDesc.setTextSize(11);
        mvDesc.setTextColor(Color.rgb(185, 195, 210));
        mvTextCol.addView(mvDesc);
        movesetCard.addView(mvTextCol);

        final TextView mvPill = new TextView(this);
        mvPill.setTextSize(11);
        mvPill.setTypeface(Typeface.DEFAULT_BOLD);
        mvPill.setTextColor(Color.WHITE);
        mvPill.setPadding(dp(10), dp(5), dp(10), dp(5));
        LinearLayout.LayoutParams mplp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        mplp.leftMargin = dp(10);
        mvPill.setLayoutParams(mplp);
        movesetCard.addView(mvPill);

        final Runnable styleMovesetCard = () -> {
            boolean on = movesetOn[0];
            GradientDrawable cbg = new GradientDrawable();
            cbg.setColor(on ? colMovesetOnBg : colCard);
            cbg.setCornerRadius(dp(10));
            cbg.setStroke(dp(on ? 2 : 1), on ? colMovesetOnStroke : Color.rgb(66, 72, 92));
            movesetCard.setBackground(cbg);

            GradientDrawable pbg = new GradientDrawable();
            pbg.setColor(on ? colMovesetOnStroke : Color.rgb(74, 80, 98));
            pbg.setCornerRadius(dp(14));
            mvPill.setBackground(pbg);
            mvPill.setText(on ? "ON" : "OFF");
        };
        styleMovesetCard.run();

        movesetCard.setOnClickListener(v -> {
            movesetOn[0] = !movesetOn[0];
            prefs.edit().putBoolean(LauncherActivity.KEY_SET_CHAR_MOVESET, movesetOn[0]).apply();
            BridgeNative.setCharacterMoveset(movesetOn[0]);
            styleMovesetCard.run();
            if (parentBtn != null)
                parentBtn.setText(charModelButtonText(prefs));
            BootLog.append(GameActivity.this, "character moveset toggled: " + (movesetOn[0] ? "ON" : "OFF"));
            Toast.makeText(GameActivity.this,
                    "Character Moveset: " + (movesetOn[0] ? "ON" : "OFF"),
                    Toast.LENGTH_SHORT).show();
        });
        root.addView(movesetCard);

        for (String[] grp : groups) {
            root.addView(menuHeading(grp[0]));
            for (int g = 1; g < grp.length; g++) {
                final int idx = Integer.parseInt(grp[g]);
                final boolean selected = (idx == currentIdx);

                LinearLayout card = new LinearLayout(this);
                card.setOrientation(LinearLayout.HORIZONTAL);
                card.setGravity(Gravity.CENTER_VERTICAL);
                card.setPadding(dp(12), dp(10), dp(12), dp(10));
                GradientDrawable bg = new GradientDrawable();
                bg.setColor(selected ? colCardActive : colCard);
                bg.setCornerRadius(dp(10));
                bg.setStroke(dp(selected ? 2 : 1), selected ? colAccent : Color.rgb(58, 64, 82));
                card.setBackground(bg);
                LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(
                        LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
                clp.topMargin = dp(6);
                card.setLayoutParams(clp);

                View dot = new View(this);
                GradientDrawable dotBg = new GradientDrawable();
                dotBg.setShape(GradientDrawable.OVAL);
                dotBg.setColor(swatchColors[idx]);
                dotBg.setStroke(dp(1), Color.argb(120, 255, 255, 255));
                dot.setBackground(dotBg);
                LinearLayout.LayoutParams dlp = new LinearLayout.LayoutParams(dp(14), dp(14));
                dlp.rightMargin = dp(12);
                dot.setLayoutParams(dlp);
                card.addView(dot);

                LinearLayout textCol = new LinearLayout(this);
                textCol.setOrientation(LinearLayout.VERTICAL);
                textCol.setLayoutParams(new LinearLayout.LayoutParams(
                        0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));

                TextView title = new TextView(this);
                title.setText(LauncherActivity.CHAR_MODEL_LABELS[idx]);
                title.setTextSize(14);
                title.setTypeface(Typeface.DEFAULT_BOLD);
                title.setTextColor(Color.WHITE);
                textCol.addView(title);

                TextView desc = new TextView(this);
                desc.setText(subtitles[idx]);
                desc.setTextSize(11);
                desc.setTextColor(Color.rgb(175, 182, 198));
                textCol.addView(desc);

                card.addView(textCol);

                if (selected) {
                    TextView badge = new TextView(this);
                    badge.setText("ACTIVE");
                    badge.setTextSize(10);
                    badge.setTypeface(Typeface.DEFAULT_BOLD);
                    badge.setTextColor(Color.WHITE);
                    badge.setPadding(dp(8), dp(3), dp(8), dp(3));
                    GradientDrawable badgeBg = new GradientDrawable();
                    badgeBg.setColor(colAccent);
                    badgeBg.setCornerRadius(dp(6));
                    badge.setBackground(badgeBg);
                    LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(
                            LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
                    blp.leftMargin = dp(8);
                    badge.setLayoutParams(blp);
                    card.addView(badge);
                }

                card.setOnClickListener(v -> {
                    SharedPreferences.Editor ed = prefs.edit()
                            .putString(LauncherActivity.KEY_SET_CHAR_MODEL,
                                    LauncherActivity.CHAR_MODEL_VALUES[idx]);
                    if ((idx == 9 || idx == 10) && !movesetOn[0]) {
                        movesetOn[0] = true;
                        ed.putBoolean(LauncherActivity.KEY_SET_CHAR_MOVESET, true);
                        BridgeNative.setCharacterMoveset(true);
                    }
                    ed.apply();
                    currentCharModel = idx;
                    BridgeNative.setCharacterModel(idx);
                    if (overlay != null) {
                        overlay.setSummonerHudVisible(idx == 10);
                        overlay.setCjHudVisible(idx == 11);
                    }
                    if (parentBtn != null)
                        parentBtn.setText(charModelButtonText(prefs));
                    BootLog.append(GameActivity.this, "character model selected: "
                            + idx + " (" + LauncherActivity.CHAR_MODEL_LABELS[idx] + ")");
                    Toast.makeText(GameActivity.this,
                            "Character: " + LauncherActivity.CHAR_MODEL_LABELS[idx],
                            Toast.LENGTH_SHORT).show();
                    safeDismiss(configDialog);
                    configDialog = null;
                });

                root.addView(card);
            }
        }

        Button closeBtn = menuBtn("Close", Color.rgb(46, 52, 68), v -> {
            safeDismiss(configDialog);
            configDialog = null;
        });
        LinearLayout.LayoutParams closeLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, dp(42));
        closeLp.topMargin = dp(14);
        closeBtn.setLayoutParams(closeLp);
        root.addView(closeBtn);

        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(colBg);
        scroll.addView(root);

        configDialog = new AlertDialog.Builder(this)
                .setView(scroll)
                .setOnDismissListener(d -> {
                    if (configDialog == d)
                        configDialog = null;
                })
                .create();
        configDialog.show();
    }

    // ---- In-Game Keyboard & Mouse Keybinds Configuration -----------------

    private void styleBindPill(Button btn, String text, boolean bound) {
        btn.setText(text);
        GradientDrawable d = new GradientDrawable();
        d.setColor(bound ? Color.rgb(46, 52, 68) : Color.rgb(66, 36, 40));
        d.setCornerRadius(dp(8));
        d.setStroke(dp(1), bound ? Color.rgb(100, 112, 140) : Color.rgb(155, 70, 70));
        btn.setBackground(d);
        btn.setTextColor(bound ? Color.WHITE : Color.rgb(235, 175, 175));
    }

    private void openKbMouseConfigDialog() {
        safeDismiss(configDialog);
        final SharedPreferences prefs = getSharedPreferences(LauncherActivity.PREFS, MODE_PRIVATE);
        final int colBg = Color.rgb(18, 20, 28);
        final int colRow = Color.rgb(38, 42, 54);
        final int colAccent = Color.rgb(255, 122, 26);
        final int colRed = Color.rgb(155, 42, 42);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(colBg);
        root.setPadding(dp(16), dp(14), dp(16), dp(16));

        TextView header = new TextView(this);
        header.setText("KEYBOARD & MOUSE CONTROLS");
        header.setTextSize(16);
        header.setTypeface(Typeface.DEFAULT_BOLD);
        header.setTextColor(Color.WHITE);
        root.addView(header);

        TextView sub = new TextView(this);
        sub.setText("Tap any action to press a key, mouse button, or scroll wheel. Changes apply immediately.");
        sub.setTextSize(12);
        sub.setTextColor(Color.rgb(175, 182, 198));
        LinearLayout.LayoutParams subLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        subLp.topMargin = dp(4);
        sub.setLayoutParams(subLp);
        root.addView(sub);

        LinearLayout.LayoutParams rowLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, dp(40));
        rowLp.topMargin = dp(6);

        // Mouse behavior settings
        root.addView(menuHeading("MOUSE BEHAVIOR"));

        final Button[] modeBtn = new Button[1];
        modeBtn[0] = menuBtn("Mouse Move Mode: " + InputBindings.mouseModeLabel(mouseMode), colRow, v -> {
            String next = cycleOf(InputBindings.MOUSE_MODE_VALUES, mouseMode);
            prefs.edit().putString(InputBindings.KEY_MOUSE_MODE, next).apply();
            reloadInputConfig(prefs);
            modeBtn[0].setText("Mouse Move Mode: " + InputBindings.mouseModeLabel(mouseMode));
        });
        modeBtn[0].setLayoutParams(rowLp);
        root.addView(modeBtn[0]);

        final Button[] sensBtn = new Button[1];
        sensBtn[0] = menuBtn("Mouse Sensitivity: " + InputBindings.mouseSensLabel(mouseSens), colRow, v -> {
            String next = cycleOf(InputBindings.MOUSE_SENS_VALUES, mouseSens);
            prefs.edit().putString(InputBindings.KEY_MOUSE_SENS, next).apply();
            reloadInputConfig(prefs);
            sensBtn[0].setText("Mouse Sensitivity: " + InputBindings.mouseSensLabel(mouseSens));
        });
        sensBtn[0].setLayoutParams(rowLp);
        root.addView(sensBtn[0]);

        final Button[] invBtn = new Button[1];
        invBtn[0] = menuBtn("Invert Mouse X: " + (mouseInvertX ? "ON" : "OFF"), colRow, v -> {
            boolean next = !mouseInvertX;
            prefs.edit().putBoolean(InputBindings.KEY_MOUSE_INVERT_X, next).apply();
            reloadInputConfig(prefs);
            invBtn[0].setText("Invert Mouse X: " + (mouseInvertX ? "ON" : "OFF"));
        });
        invBtn[0].setLayoutParams(rowLp);
        root.addView(invBtn[0]);

        // Bindable action rows grouped by section
        final Map<String, Button> bindButtons = new LinkedHashMap<>();
        final Runnable refreshAll = () -> {
            reloadInputConfig(prefs);
            modeBtn[0].setText("Mouse Move Mode: " + InputBindings.mouseModeLabel(mouseMode));
            sensBtn[0].setText("Mouse Sensitivity: " + InputBindings.mouseSensLabel(mouseSens));
            invBtn[0].setText("Invert Mouse X: " + (mouseInvertX ? "ON" : "OFF"));
            for (InputBindings.ActionDef def : InputBindings.KB_ACTIONS) {
                Button b = bindButtons.get(def.id);
                if (b != null) {
                    int code = InputBindings.kbCode(prefs, def.id);
                    styleBindPill(b, InputBindings.codeLabel(code), code != InputBindings.CODE_NONE);
                }
            }
        };

        String lastSection = null;
        for (final InputBindings.ActionDef def : InputBindings.KB_ACTIONS) {
            if (!def.section.equals(lastSection)) {
                lastSection = def.section;
                root.addView(menuHeading(def.section));
            }
            LinearLayout row = new LinearLayout(this);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT, dp(40));
            lp.topMargin = dp(5);
            row.setLayoutParams(lp);

            TextView lbl = new TextView(this);
            lbl.setText(def.label);
            lbl.setTextSize(12);
            lbl.setTextColor(Color.rgb(220, 224, 234));
            lbl.setGravity(Gravity.CENTER_VERTICAL);
            lbl.setLayoutParams(new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 1.35f));
            row.addView(lbl);

            int code = InputBindings.kbCode(prefs, def.id);
            Button bindBtn = menuBtn(InputBindings.codeLabel(code), colRow,
                    v -> openKbMouseCaptureDialog(def, refreshAll));
            bindBtn.setTextSize(12);
            styleBindPill(bindBtn, InputBindings.codeLabel(code), code != InputBindings.CODE_NONE);
            LinearLayout.LayoutParams bp = new LinearLayout.LayoutParams(0, dp(36), 1.0f);
            bp.leftMargin = dp(8);
            bindBtn.setLayoutParams(bp);
            row.addView(bindBtn);
            row.setOnClickListener(v -> openKbMouseCaptureDialog(def, refreshAll));

            bindButtons.put(def.id, bindBtn);
            root.addView(row);
        }

        // Footer
        LinearLayout foot = new LinearLayout(this);
        foot.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams fp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, dp(44));
        fp.topMargin = dp(14);
        foot.setLayoutParams(fp);
        LinearLayout.LayoutParams half = new LinearLayout.LayoutParams(0, dp(44), 1f);
        half.rightMargin = dp(6);
        LinearLayout.LayoutParams halfR = new LinearLayout.LayoutParams(0, dp(44), 1f);
        halfR.leftMargin = dp(6);

        Button resetBtn = menuBtn("Reset Defaults", colRed, v -> {
            InputBindings.resetKbDefaults(prefs);
            refreshAll.run();
            Toast.makeText(this, "Keyboard & Mouse defaults restored", Toast.LENGTH_SHORT).show();
        });
        resetBtn.setLayoutParams(half);
        Button doneBtn = menuBtn("Done", colAccent, v -> {
            safeDismiss(configDialog);
            configDialog = null;
        });
        doneBtn.setLayoutParams(halfR);
        foot.addView(resetBtn);
        foot.addView(doneBtn);
        root.addView(foot);

        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(colBg);
        scroll.addView(root);

        configDialog = new AlertDialog.Builder(this)
                .setView(scroll)
                .setOnDismissListener(d -> {
                    if (configDialog == d)
                        configDialog = null;
                })
                .create();
        configDialog.show();
    }

    private void openKbMouseCaptureDialog(final InputBindings.ActionDef def, final Runnable onChanged) {
        safeDismiss(captureDialog);
        final SharedPreferences prefs = getSharedPreferences(LauncherActivity.PREFS, MODE_PRIVATE);
        final int colBg = Color.rgb(20, 22, 30);
        final int colRow = Color.rgb(42, 46, 60);
        final int colRed = Color.rgb(155, 42, 42);
        final long readyAtMs = SystemClock.uptimeMillis() + 180L;
        final boolean[] bound = {false};

        final java.util.function.IntConsumer commitCode = code -> {
            if (bound[0])
                return;
            bound[0] = true;
            String cleared = InputBindings.saveKbBinding(prefs, def.id, code);
            onChanged.run();
            String msg = def.label + " \u2192 " + InputBindings.codeLabel(code);
            if (cleared != null)
                msg += " (unbound " + cleared + ")";
            Toast.makeText(GameActivity.this, msg, Toast.LENGTH_SHORT).show();
            safeDismiss(captureDialog);
            captureDialog = null;
        };

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(colBg);
        root.setPadding(dp(18), dp(16), dp(18), dp(16));

        TextView title = new TextView(this);
        title.setText("Bind: " + def.label);
        title.setTextSize(16);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(Color.WHITE);
        root.addView(title);

        TextView cur = new TextView(this);
        cur.setText("Current: " + InputBindings.codeLabel(InputBindings.kbCode(prefs, def.id)));
        cur.setTextSize(12);
        cur.setTextColor(Color.rgb(180, 188, 204));
        LinearLayout.LayoutParams curLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        curLp.topMargin = dp(4);
        cur.setLayoutParams(curLp);
        root.addView(cur);

        // Highlighted capture target box for mouse clicks / wheel / keyboard
        TextView captureBox = new TextView(this);
        captureBox.setText("Press any Keyboard Key,\nclick any Mouse Button, or Scroll Wheel\ninside this box");
        captureBox.setTextSize(14);
        captureBox.setTypeface(Typeface.DEFAULT_BOLD);
        captureBox.setTextColor(Color.WHITE);
        captureBox.setGravity(Gravity.CENTER);
        captureBox.setPadding(dp(16), dp(26), dp(16), dp(26));
        GradientDrawable boxBg = new GradientDrawable();
        boxBg.setColor(Color.rgb(30, 34, 48));
        boxBg.setCornerRadius(dp(12));
        boxBg.setStroke(dp(2), Color.rgb(255, 122, 26));
        captureBox.setBackground(boxBg);
        LinearLayout.LayoutParams boxLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        boxLp.topMargin = dp(14);
        boxLp.bottomMargin = dp(14);
        captureBox.setLayoutParams(boxLp);

        captureBox.setOnTouchListener((v, ev) -> {
            if (SystemClock.uptimeMillis() < readyAtMs || !TouchOverlay.isMouseEvent(ev))
                return true;
            int act = ev.getActionMasked();
            if (act == MotionEvent.ACTION_DOWN || act == MotionEvent.ACTION_BUTTON_PRESS) {
                int bs = ev.getButtonState();
                int code = InputBindings.CODE_NONE;
                for (int bit : MOUSE_BUTTON_BITS) {
                    if ((bs & bit) != 0) {
                        code = InputBindings.mouseCodeForButtonBit(bit);
                        break;
                    }
                }
                if (code == InputBindings.CODE_NONE && bs == 0) {
                    code = InputBindings.MOUSE_LEFT;
                }
                if (code != InputBindings.CODE_NONE)
                    commitCode.accept(code);
            }
            return true;
        });

        captureBox.setOnGenericMotionListener((v, ev) -> {
            if (SystemClock.uptimeMillis() < readyAtMs || !TouchOverlay.isMouseEvent(ev))
                return false;
            int act = ev.getActionMasked();
            if (act == MotionEvent.ACTION_SCROLL) {
                float vs = ev.getAxisValue(MotionEvent.AXIS_VSCROLL);
                if (vs > 0.01f) {
                    commitCode.accept(InputBindings.MOUSE_WHEEL_UP);
                    return true;
                } else if (vs < -0.01f) {
                    commitCode.accept(InputBindings.MOUSE_WHEEL_DOWN);
                    return true;
                }
            } else if (act == MotionEvent.ACTION_BUTTON_PRESS) {
                int bs = ev.getButtonState();
                for (int bit : MOUSE_BUTTON_BITS) {
                    if ((bs & bit) != 0) {
                        int code = InputBindings.mouseCodeForButtonBit(bit);
                        if (code != InputBindings.CODE_NONE) {
                            commitCode.accept(code);
                            return true;
                        }
                    }
                }
            }
            return false;
        });
        root.addView(captureBox);

        LinearLayout btnRow = new LinearLayout(this);
        btnRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams bLp = new LinearLayout.LayoutParams(0, dp(42), 1f);
        bLp.rightMargin = dp(5);
        LinearLayout.LayoutParams bLpM = new LinearLayout.LayoutParams(0, dp(42), 1f);
        bLpM.leftMargin = dp(3);
        bLpM.rightMargin = dp(3);
        LinearLayout.LayoutParams bLpR = new LinearLayout.LayoutParams(0, dp(42), 1f);
        bLpR.leftMargin = dp(5);

        Button pickMouseBtn = menuBtn("Mouse...", colRow, v -> openMouseCodePicker(def, commitCode));
        pickMouseBtn.setLayoutParams(bLp);
        Button clearBtn = menuBtn("Clear", colRed, v -> commitCode.accept(InputBindings.CODE_NONE));
        clearBtn.setLayoutParams(bLpM);
        Button cancelBtn = menuBtn("Cancel", colRow, v -> {
            safeDismiss(captureDialog);
            captureDialog = null;
        });
        cancelBtn.setLayoutParams(bLpR);
        btnRow.addView(pickMouseBtn);
        btnRow.addView(clearBtn);
        btnRow.addView(cancelBtn);
        root.addView(btnRow);

        captureDialog = new AlertDialog.Builder(this)
                .setView(root)
                .setOnDismissListener(d -> {
                    if (captureDialog == d)
                        captureDialog = null;
                })
                .create();
        captureDialog.setOnKeyListener((d, keyCode, ev) -> {
            if (keyCode == KeyEvent.KEYCODE_VOLUME_UP
                    || keyCode == KeyEvent.KEYCODE_VOLUME_DOWN
                    || keyCode == KeyEvent.KEYCODE_VOLUME_MUTE) {
                return false;
            }
            // Ignore Android's synthetic KEYCODE_BACK generated on RMB click.
            if (keyCode == KeyEvent.KEYCODE_BACK
                    && (ev.getSource() & InputDevice.SOURCE_MOUSE) == InputDevice.SOURCE_MOUSE) {
                return true;
            }
            if (SystemClock.uptimeMillis() < readyAtMs)
                return true;
            if (ev.getAction() == KeyEvent.ACTION_DOWN && ev.getRepeatCount() == 0) {
                if (!isGamepadKeyEvent(ev) && keyCode != KeyEvent.KEYCODE_UNKNOWN) {
                    commitCode.accept(keyCode);
                    return true;
                }
            }
            return ev.getAction() == KeyEvent.ACTION_DOWN || ev.getAction() == KeyEvent.ACTION_UP;
        });
        captureDialog.show();
        if (captureDialog.getWindow() != null && captureDialog.getWindow().getDecorView() != null) {
            // Only capture scroll wheel dialog-wide; mouse button clicks stay scoped to
            // captureBox so clicking Cancel / Clear / Mouse... with a mouse works normally.
            captureDialog.getWindow().getDecorView().setOnGenericMotionListener((v, ev) -> {
                if (SystemClock.uptimeMillis() < readyAtMs || !TouchOverlay.isMouseEvent(ev))
                    return false;
                if (ev.getActionMasked() == MotionEvent.ACTION_SCROLL) {
                    float vs = ev.getAxisValue(MotionEvent.AXIS_VSCROLL);
                    if (vs > 0.01f) {
                        commitCode.accept(InputBindings.MOUSE_WHEEL_UP);
                        return true;
                    } else if (vs < -0.01f) {
                        commitCode.accept(InputBindings.MOUSE_WHEEL_DOWN);
                        return true;
                    }
                }
                return false;
            });
        }
    }

    private void openMouseCodePicker(final InputBindings.ActionDef def,
                                     final java.util.function.IntConsumer commitCode) {
        final int[] codes = {
                InputBindings.MOUSE_LEFT,
                InputBindings.MOUSE_RIGHT,
                InputBindings.MOUSE_MIDDLE,
                InputBindings.MOUSE_BACK,
                InputBindings.MOUSE_FORWARD,
                InputBindings.MOUSE_WHEEL_UP,
                InputBindings.MOUSE_WHEEL_DOWN,
        };
        final String[] labels = new String[codes.length];
        for (int i = 0; i < codes.length; i++)
            labels[i] = InputBindings.codeLabel(codes[i]);
        new AlertDialog.Builder(this)
                .setTitle("Mouse Input for " + def.label)
                .setItems(labels, (d, which) -> commitCode.accept(codes[which]))
                .setNegativeButton("Cancel", null)
                .show();
    }

    // ---- In-Game Physical Controller Configuration -----------------------

    private boolean isGenericPadUiActive(SharedPreferences prefs) {
        PadMapping.DetectedController dc = PadMapping.detectController(activeGamepadDeviceId);
        if (dc != null)
            return dc.usesGenericButtons;
        return PadMapping.isGenericPreset(prefs.getString(PadMapping.KEY_PAD_PROFILE, ""));
    }

    private void openControllerConfigDialog() {
        safeDismiss(configDialog);
        final SharedPreferences prefs = getSharedPreferences(LauncherActivity.PREFS, MODE_PRIVATE);
        final int colBg = Color.rgb(18, 20, 28);
        final int colRow = Color.rgb(38, 42, 54);
        final int colAccent = Color.rgb(255, 122, 26);
        final int colGreen = Color.rgb(38, 134, 72);
        final int colBlue = Color.rgb(44, 88, 152);
        final int colRed = Color.rgb(155, 42, 42);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(colBg);
        root.setPadding(dp(16), dp(14), dp(16), dp(16));

        TextView header = new TextView(this);
        header.setText("CONTROLLER CONTROLS");
        header.setTextSize(16);
        header.setTypeface(Typeface.DEFAULT_BOLD);
        header.setTextColor(Color.WHITE);
        root.addView(header);

        TextView sub = new TextView(this);
        sub.setText("Works with Xbox, PlayStation, Switch, and Generic USB controllers. Tap Auto-Map for instant setup, or tap any action to press a button.");
        sub.setTextSize(12);
        sub.setTextColor(Color.rgb(175, 182, 198));
        LinearLayout.LayoutParams subLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        subLp.topMargin = dp(4);
        sub.setLayoutParams(subLp);
        root.addView(sub);

        // Detected controller status banner
        final TextView devBanner = new TextView(this);
        devBanner.setTextSize(12);
        devBanner.setPadding(dp(12), dp(9), dp(12), dp(9));
        GradientDrawable bannerBg = new GradientDrawable();
        bannerBg.setColor(Color.rgb(28, 32, 44));
        bannerBg.setCornerRadius(dp(8));
        bannerBg.setStroke(dp(1), Color.rgb(66, 74, 96));
        devBanner.setBackground(bannerBg);
        LinearLayout.LayoutParams bannerLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        bannerLp.topMargin = dp(10);
        devBanner.setLayoutParams(bannerLp);
        root.addView(devBanner);

        // Auto-Map & Presets row
        LinearLayout autoRow = new LinearLayout(this);
        autoRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams autoRowLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, dp(42));
        autoRowLp.topMargin = dp(8);
        autoRow.setLayoutParams(autoRowLp);
        LinearLayout.LayoutParams autoHalfL = new LinearLayout.LayoutParams(0, dp(42), 1.15f);
        autoHalfL.rightMargin = dp(5);
        LinearLayout.LayoutParams autoHalfR = new LinearLayout.LayoutParams(0, dp(42), 0.85f);
        autoHalfR.leftMargin = dp(5);

        LinearLayout.LayoutParams rowLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, dp(40));
        rowLp.topMargin = dp(6);

        final Map<String, Button> targetButtons = new LinkedHashMap<>();
        final Button[] dzBtn = new Button[1];
        final Button[] swapBtn = new Button[1];
        final Button[] sprintBtn = new Button[1];

        final Runnable refreshAll = () -> {
            reloadInputConfig(prefs);
            PadMapping.DetectedController dc = PadMapping.detectController(activeGamepadDeviceId);
            boolean preferGeneric = dc != null
                    ? dc.usesGenericButtons
                    : PadMapping.isGenericPreset(prefs.getString(PadMapping.KEY_PAD_PROFILE, ""));
            if (dc != null) {
                devBanner.setText("\u25cf Connected: " + dc.name + "\nDetected type: " + dc.typeLabel);
                devBanner.setTextColor(Color.rgb(142, 232, 168));
            } else {
                String savedProfile = prefs.getString(PadMapping.KEY_PAD_PROFILE, "");
                String profNote = savedProfile.isEmpty()
                        ? "Default (Xbox / PlayStation / Generic USB ready)"
                        : PadMapping.presetLabel(savedProfile);
                devBanner.setText("No physical controller detected\nActive layout: " + profNote);
                devBanner.setTextColor(Color.rgb(188, 194, 210));
            }
            if (dzBtn[0] != null)
                dzBtn[0].setText("Stick Deadzone: " + prefs.getString(InputBindings.KEY_PAD_DEADZONE, "15") + "%");
            if (swapBtn[0] != null)
                swapBtn[0].setText("Swap Left / Right Sticks: " + (padSwapSticks ? "ON" : "OFF"));
            if (sprintBtn[0] != null)
                sprintBtn[0].setText("Double-Tap Sprint Assist: " + (padSprintAssist ? "ON" : "OFF"));
            for (String target : PadMapping.TARGETS) {
                Button b = targetButtons.get(target);
                if (b != null) {
                    String summary = PadMapping.padSummaryForTarget(prefs, target, preferGeneric);
                    styleBindPill(b, summary, !"Unbound".equals(summary));
                }
            }
        };

        Button autoMapBtn = menuBtn("Auto-Map Controller", colGreen, v -> {
            PadMapping.DetectedController dc = PadMapping.detectController(activeGamepadDeviceId);
            if (dc != null) {
                String label = PadMapping.applyPreset(prefs, dc.preset);
                refreshAll.run();
                Toast.makeText(this, "Auto-mapped for " + dc.name + " (" + label + ")",
                        Toast.LENGTH_LONG).show();
            } else {
                openPadPresetPicker(prefs, refreshAll, "No Controller Detected - Pick Preset");
            }
        });
        autoMapBtn.setLayoutParams(autoHalfL);

        Button presetsBtn = menuBtn("Presets...", colBlue, v ->
                openPadPresetPicker(prefs, refreshAll, "Controller Layout Presets"));
        presetsBtn.setLayoutParams(autoHalfR);

        autoRow.addView(autoMapBtn);
        autoRow.addView(presetsBtn);
        root.addView(autoRow);

        // Stick & assist settings
        root.addView(menuHeading("STICKS & ASSIST"));

        dzBtn[0] = menuBtn("Stick Deadzone: " + prefs.getString(InputBindings.KEY_PAD_DEADZONE, "15") + "%", colRow, v -> {
            String next = cycleOf(InputBindings.PAD_DEADZONE_VALUES,
                    prefs.getString(InputBindings.KEY_PAD_DEADZONE, "15"));
            prefs.edit().putString(InputBindings.KEY_PAD_DEADZONE, next).apply();
            reloadInputConfig(prefs);
            dzBtn[0].setText("Stick Deadzone: " + next + "%");
        });
        dzBtn[0].setLayoutParams(rowLp);
        root.addView(dzBtn[0]);

        swapBtn[0] = menuBtn("Swap Left / Right Sticks: " + (padSwapSticks ? "ON" : "OFF"), colRow, v -> {
            boolean next = !padSwapSticks;
            prefs.edit().putBoolean(InputBindings.KEY_PAD_SWAP_STICKS, next).apply();
            reloadInputConfig(prefs);
            swapBtn[0].setText("Swap Left / Right Sticks: " + (padSwapSticks ? "ON" : "OFF"));
        });
        swapBtn[0].setLayoutParams(rowLp);
        root.addView(swapBtn[0]);

        sprintBtn[0] = menuBtn("Double-Tap Sprint Assist: " + (padSprintAssist ? "ON" : "OFF"), colRow, v -> {
            boolean next = !padSprintAssist;
            prefs.edit().putBoolean(InputBindings.KEY_PAD_SPRINT_ASSIST, next).apply();
            reloadInputConfig(prefs);
            sprintBtn[0].setText("Double-Tap Sprint Assist: " + (padSprintAssist ? "ON" : "OFF"));
        });
        sprintBtn[0].setLayoutParams(rowLp);
        root.addView(sprintBtn[0]);

        // PS2 Button targets
        root.addView(menuHeading("BUTTON MAPPING (PS2 GOD HAND)"));
        boolean initialGeneric = isGenericPadUiActive(prefs);

        for (final String target : PadMapping.TARGETS) {
            if (PadMapping.isNone(target))
                continue;
            LinearLayout row = new LinearLayout(this);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT, dp(40));
            lp.topMargin = dp(5);
            row.setLayoutParams(lp);

            TextView lbl = new TextView(this);
            lbl.setText(PadMapping.targetGameLabel(target));
            lbl.setTextSize(12);
            lbl.setTextColor(Color.rgb(220, 224, 234));
            lbl.setGravity(Gravity.CENTER_VERTICAL);
            lbl.setLayoutParams(new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.MATCH_PARENT, 1.35f));
            row.addView(lbl);

            String summary = PadMapping.padSummaryForTarget(prefs, target, initialGeneric);
            Button bindBtn = menuBtn(summary, colRow, v -> openPadCaptureDialog(target, refreshAll));
            bindBtn.setTextSize(12);
            styleBindPill(bindBtn, summary, !"Unbound".equals(summary));
            LinearLayout.LayoutParams bp = new LinearLayout.LayoutParams(0, dp(36), 1.0f);
            bp.leftMargin = dp(8);
            bindBtn.setLayoutParams(bp);
            row.addView(bindBtn);
            row.setOnClickListener(v -> openPadCaptureDialog(target, refreshAll));

            targetButtons.put(target, bindBtn);
            root.addView(row);
        }

        // Populate banner & current summaries cleanly
        refreshAll.run();

        // Footer
        LinearLayout foot = new LinearLayout(this);
        foot.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams fp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, dp(44));
        fp.topMargin = dp(14);
        foot.setLayoutParams(fp);
        LinearLayout.LayoutParams half = new LinearLayout.LayoutParams(0, dp(44), 1f);
        half.rightMargin = dp(6);
        LinearLayout.LayoutParams halfR = new LinearLayout.LayoutParams(0, dp(44), 1f);
        halfR.leftMargin = dp(6);

        Button resetBtn = menuBtn("Reset Defaults", colRed, v -> {
            PadMapping.resetPadDefaults(prefs);
            refreshAll.run();
            Toast.makeText(this, "Controller defaults restored", Toast.LENGTH_SHORT).show();
        });
        resetBtn.setLayoutParams(half);
        Button doneBtn = menuBtn("Done", colAccent, v -> {
            safeDismiss(configDialog);
            configDialog = null;
        });
        doneBtn.setLayoutParams(halfR);
        foot.addView(resetBtn);
        foot.addView(doneBtn);
        root.addView(foot);

        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(colBg);
        scroll.addView(root);

        configDialog = new AlertDialog.Builder(this)
                .setView(scroll)
                .setOnDismissListener(d -> {
                    if (configDialog == d)
                        configDialog = null;
                })
                .create();
        configDialog.show();
    }

    private void openPadPresetPicker(final SharedPreferences prefs,
                                     final Runnable onApplied,
                                     final String title) {
        final PadMapping.DetectedController dc = PadMapping.detectController(activeGamepadDeviceId);
        final List<String> labels = new ArrayList<>();
        final List<String> ids = new ArrayList<>();
        if (dc != null) {
            labels.add("Auto-Detect: " + dc.name + " (" + dc.typeLabel + ")");
            ids.add(dc.preset);
        }
        for (int i = 0; i < PadMapping.PRESET_IDS.length; i++) {
            labels.add(PadMapping.PRESET_LABELS[i]);
            ids.add(PadMapping.PRESET_IDS[i]);
        }
        new AlertDialog.Builder(this)
                .setTitle(title)
                .setItems(labels.toArray(new String[0]), (d, which) -> {
                    String presetId = ids.get(which);
                    String appliedLabel = PadMapping.applyPreset(prefs, presetId);
                    onApplied.run();
                    Toast.makeText(this, "Applied: " + appliedLabel, Toast.LENGTH_SHORT).show();
                })
                .setNegativeButton("Cancel", null)
                .show();
    }

    private void openPadCaptureDialog(final String target, final Runnable onChanged) {
        safeDismiss(captureDialog);
        final SharedPreferences prefs = getSharedPreferences(LauncherActivity.PREFS, MODE_PRIVATE);
        final int colBg = Color.rgb(20, 22, 30);
        final int colRow = Color.rgb(42, 46, 60);
        final int colRed = Color.rgb(155, 42, 42);
        final long readyAtMs = SystemClock.uptimeMillis() + 180L;
        final boolean[] bound = {false};
        final boolean preferGeneric = isGenericPadUiActive(prefs);

        final java.util.function.Consumer<String> commitPadKey = physKey -> {
            if (bound[0])
                return;
            bound[0] = true;
            String note = PadMapping.bindPadKeyToTarget(prefs, physKey, target);
            onChanged.run();
            String msg = PadMapping.targetLabel(target) + " \u2192 " + PadMapping.padKeyLabel(physKey);
            if (note != null)
                msg += " (" + note + ")";
            Toast.makeText(GameActivity.this, msg, Toast.LENGTH_SHORT).show();
            safeDismiss(captureDialog);
            captureDialog = null;
        };

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(colBg);
        root.setPadding(dp(18), dp(16), dp(18), dp(16));

        TextView title = new TextView(this);
        title.setText("Bind: " + PadMapping.targetGameLabel(target));
        title.setTextSize(16);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(Color.WHITE);
        root.addView(title);

        TextView cur = new TextView(this);
        cur.setText("Current: " + PadMapping.padSummaryForTarget(prefs, target, preferGeneric));
        cur.setTextSize(12);
        cur.setTextColor(Color.rgb(180, 188, 204));
        LinearLayout.LayoutParams curLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        curLp.topMargin = dp(4);
        cur.setLayoutParams(curLp);
        root.addView(cur);

        TextView prompt = new TextView(this);
        prompt.setText("Press any Controller Button,\nTrigger (LT / RT), or D-Pad...");
        prompt.setTextSize(14);
        prompt.setTypeface(Typeface.DEFAULT_BOLD);
        prompt.setTextColor(Color.WHITE);
        prompt.setGravity(Gravity.CENTER);
        prompt.setPadding(dp(16), dp(26), dp(16), dp(26));
        GradientDrawable boxBg = new GradientDrawable();
        boxBg.setColor(Color.rgb(30, 34, 48));
        boxBg.setCornerRadius(dp(12));
        boxBg.setStroke(dp(2), Color.rgb(255, 122, 26));
        prompt.setBackground(boxBg);
        LinearLayout.LayoutParams boxLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        boxLp.topMargin = dp(14);
        boxLp.bottomMargin = dp(14);
        prompt.setLayoutParams(boxLp);
        root.addView(prompt);

        LinearLayout btnRow = new LinearLayout(this);
        btnRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams bLp = new LinearLayout.LayoutParams(0, dp(42), 1.1f);
        bLp.rightMargin = dp(5);
        LinearLayout.LayoutParams bLpM = new LinearLayout.LayoutParams(0, dp(42), 0.9f);
        bLpM.leftMargin = dp(3);
        bLpM.rightMargin = dp(3);
        LinearLayout.LayoutParams bLpR = new LinearLayout.LayoutParams(0, dp(42), 0.9f);
        bLpR.leftMargin = dp(5);

        Button pickBtn = menuBtn("Pick...", colRow, v -> openPadManualPicker(target, preferGeneric, commitPadKey));
        pickBtn.setLayoutParams(bLp);
        Button clearBtn = menuBtn("Clear", colRed, v -> {
            PadMapping.clearPadTarget(prefs, target);
            onChanged.run();
            Toast.makeText(GameActivity.this, PadMapping.targetLabel(target) + " unbound", Toast.LENGTH_SHORT).show();
            safeDismiss(captureDialog);
            captureDialog = null;
        });
        clearBtn.setLayoutParams(bLpM);
        Button cancelBtn = menuBtn("Cancel", colRow, v -> {
            safeDismiss(captureDialog);
            captureDialog = null;
        });
        cancelBtn.setLayoutParams(bLpR);
        btnRow.addView(pickBtn);
        btnRow.addView(clearBtn);
        btnRow.addView(cancelBtn);
        root.addView(btnRow);

        captureDialog = new AlertDialog.Builder(this)
                .setView(root)
                .setOnDismissListener(d -> {
                    if (captureDialog == d)
                        captureDialog = null;
                })
                .create();
        captureDialog.setOnKeyListener((d, keyCode, ev) -> {
            if (keyCode == KeyEvent.KEYCODE_VOLUME_UP
                    || keyCode == KeyEvent.KEYCODE_VOLUME_DOWN
                    || keyCode == KeyEvent.KEYCODE_VOLUME_MUTE) {
                return false;
            }
            if (keyCode == KeyEvent.KEYCODE_ESCAPE && !isGamepadKeyEvent(ev)) {
                if (ev.getAction() == KeyEvent.ACTION_UP) {
                    safeDismiss(captureDialog);
                    captureDialog = null;
                }
                return true;
            }
            if (keyCode == KeyEvent.KEYCODE_BUTTON_MODE || ev.getScanCode() == 316) {
                if (ev.getAction() == KeyEvent.ACTION_DOWN) {
                    Toast.makeText(GameActivity.this, "Home / Mode button is reserved for Quick Menu",
                            Toast.LENGTH_SHORT).show();
                }
                return true;
            }
            if (SystemClock.uptimeMillis() < readyAtMs)
                return true;
            InputDevice dev = ev.getDevice();
            boolean nonAlphaExternal = dev != null && !dev.isVirtual()
                    && dev.getKeyboardType() != InputDevice.KEYBOARD_TYPE_ALPHABETIC;
            boolean acceptForBind = isGamepadKeyEvent(ev) || nonAlphaExternal;
            if (acceptForBind && ev.getAction() == KeyEvent.ACTION_DOWN && ev.getRepeatCount() == 0) {
                String physKey = padKeyName(ev);
                if (physKey != null) {
                    noteGamepadSeen(ev);
                    BootLog.append(GameActivity.this, "pad bind captured: target=" + target
                            + " physKey=" + physKey
                            + " keyCode=" + keyCode
                            + " scanCode=" + ev.getScanCode()
                            + " dev=" + (dev != null ? dev.getName() : "null"));
                    commitPadKey.accept(physKey);
                    return true;
                }
            }
            return acceptForBind;
        });
        captureDialog.show();
        View.OnGenericMotionListener motionCapture = (v, ev) -> {
            if (SystemClock.uptimeMillis() < readyAtMs || !isGamepadEvent(ev))
                return false;
            if (ev.getAction() != MotionEvent.ACTION_MOVE)
                return false;
            PadAxisProfile prof = axisProfileFor(ev.getDevice());
            float lt = readTriggerAxis(ev, prof, true);
            float rt = readTriggerAxis(ev, prof, false);
            if (lt > 0.6f) {
                noteGamepadSeen(ev);
                commitPadKey.accept("L2");
                return true;
            }
            if (rt > 0.6f) {
                noteGamepadSeen(ev);
                commitPadKey.accept("R2");
                return true;
            }
            float hx = ev.getAxisValue(MotionEvent.AXIS_HAT_X);
            float hy = ev.getAxisValue(MotionEvent.AXIS_HAT_Y);
            if (hx < -0.6f) {
                noteGamepadSeen(ev);
                commitPadKey.accept("DPAD_LEFT");
                return true;
            }
            if (hx > 0.6f) {
                noteGamepadSeen(ev);
                commitPadKey.accept("DPAD_RIGHT");
                return true;
            }
            if (hy < -0.6f) {
                noteGamepadSeen(ev);
                commitPadKey.accept("DPAD_UP");
                return true;
            }
            if (hy > 0.6f) {
                noteGamepadSeen(ev);
                commitPadKey.accept("DPAD_DOWN");
                return true;
            }
            return false;
        };
        root.setOnGenericMotionListener(motionCapture);
        if (captureDialog.getWindow() != null && captureDialog.getWindow().getDecorView() != null) {
            captureDialog.getWindow().getDecorView().setOnGenericMotionListener(motionCapture);
        }
    }

    private void openPadManualPicker(final String target,
                                     final boolean preferGeneric,
                                     final java.util.function.Consumer<String> commitPadKey) {
        final List<String> orderedKeys = new ArrayList<>(PadMapping.PAD_KEYS.length);
        if (preferGeneric) {
            for (String k : PadMapping.PAD_KEYS)
                if (PadMapping.isGenericPadKey(k))
                    orderedKeys.add(k);
            for (String k : PadMapping.PAD_KEYS)
                if (PadMapping.isDpadKey(k))
                    orderedKeys.add(k);
            for (String k : PadMapping.PAD_KEYS)
                if (PadMapping.isStandardPadKey(k))
                    orderedKeys.add(k);
        } else {
            for (String k : PadMapping.PAD_KEYS)
                if (PadMapping.isStandardPadKey(k) || PadMapping.isDpadKey(k))
                    orderedKeys.add(k);
            for (String k : PadMapping.PAD_KEYS)
                if (PadMapping.isGenericPadKey(k))
                    orderedKeys.add(k);
        }
        final String[] labels = new String[orderedKeys.size()];
        for (int i = 0; i < orderedKeys.size(); i++)
            labels[i] = PadMapping.padKeyLabel(orderedKeys.get(i));
        new AlertDialog.Builder(this)
                .setTitle("Controller Button for " + PadMapping.targetLabel(target))
                .setItems(labels, (d, which) -> commitPadKey.accept(orderedKeys.get(which)))
                .setNegativeButton("Cancel", null)
                .show();
    }
}
