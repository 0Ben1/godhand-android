package dev.ptraaa.godhand;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.os.Handler;
import android.os.Looper;
import android.util.StateSet;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.View;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.Map;

// The on-screen controls, m40: THREE Android-native control schemes,
// chosen by the player in the launcher (Control Style setting, default
// A). No scheme clones the PS2 pad; each one is designed for thumbs,
// following control-mockups/DESIGN-NOTE.md:
//
//   A "Brawler Clean" - floating move stick; big labelled buttons:
//     HIT / ATK 2 / ATK 3 / USE, a wide DODGE pill (direction from the
//     move stick, centred stick = backflip), ROULETTE and GOD HAND
//     pills, small TURN / TAUNT / MAP.
//   B "Gesture Evade" - move stick + attack trio + USE + bottom-row
//     TAUNT / ROULETTE / GOD HAND pills; NO dodge button: a flick in
//     the right-side EVADE ZONE is the dodge. Map = tap the top-right
//     corner where the game draws its radar.
//   C "Radial Pro" - A's fight buttons on a right-thumb arc, but
//     Roulette / God Hand / Taunt / Map collapse into one SPECIAL hub:
//     hold it, swipe to a wedge, release to fire. The 180 turn is a
//     tap on the move-stick knob.
//
// Every scheme feeds the SAME PadMapping inputs the m39 overlay
// produced: the labelled buttons are the old touch controls under
// player names (HIT = btn_square, ATK 2 = btn_cross, ATK 3 =
// btn_triangle, USE = btn_circle, TURN = btn_l1, TAUNT = btn_l2,
// ROULETTE = btn_r1, GOD HAND = btn_r2, MAP = btn_select, START =
// btn_start), resolved through the owner's remap table exactly as
// before. A dodge is a synthetic right-stick flick (TouchPad.
// setRightStick pulsed for ~140 ms) - precisely what m39's right
// stick produced when flicked. The visible right stick, the D-pad
// cluster and L3/R3 buttons are gone in every scheme (the design note
// drops them: menus still navigate because TouchPad derives D-pad
// presses from a firmly tilted move stick, and L3/R3 remain reachable
// through the remap table and a physical gamepad).
//
// Buttons stay real native android.widget.Buttons (m39 pattern:
// StateListDrawable pressed states, VIRTUAL_KEY haptics). Layout is
// per-scheme: each control persists under its own "lay_<id>_x/y", the
// move stick's position is shared by all schemes, and EDIT mode drags
// the current scheme's controls (A and C button clusters, B's buttons,
// zone and radar target, C's hub) exactly as m39 did.
//
// m41: every scheme carries a proper START button. The m40 PAUSE pill
// (64x36 at 11sp) was too small for Start's real job - players skip
// cutscenes with it - so it is now a full-size 100x48 native Button
// labelled START, centred at the top of the screen: clear of both
// fight clusters, of scheme B's evade-zone flick area and of scheme
// C's hub, and the ONLY Start surface in each scheme. It sends
// btn_start through the same gameButton path as every other pad
// button (pressed state, haptic tick, hold semantics), and it is a
// gameplay control, so it shows in every scheme and in both app modes.
//
// m42: auto-dash on a full forward push. The game's fast movement is
// triggered by a double forward flick of the move stick (two quick
// pushes to full forward with a return toward neutral between them -
// the game reads that pattern out of the left-stick stream itself).
// On a phone that means flicking twice for every dash, so when the
// player's push crosses DASH_TRIGGER_Y of forward travel, the overlay
// synthesizes exactly that pattern into the left-stick stream once -
// neutral gap, full forward, neutral gap, full forward - and then
// hands the stream back to the still-held stick, so the run continues
// for as long as the player keeps pushing. See feedLeftStick below.
public final class TouchOverlay extends FrameLayout {
    public static final String ID_STICK_LEFT = "stick_left";
    public static final String ID_STICK_RIGHT = "stick_right";

    public static final String STYLE_A = "a";
    public static final String STYLE_B = "b";
    public static final String STYLE_C = "c";

    // Every layout id that has ever been persisted (m39's PS2-layout
    // ids included), so the launcher's "Reset button layout" clears
    // all schemes at once.
    public static final String[] ALL_LAYOUT_IDS = {
            ID_STICK_LEFT, ID_STICK_RIGHT,
            "btn_triangle", "btn_circle", "btn_cross", "btn_square",
            "btn_l1", "btn_l2", "btn_r1", "btn_r2", "btn_start", "btn_select",
            "btn_dpad_up", "btn_dpad_down", "btn_dpad_left", "btn_dpad_right",
            "btn_l3", "btn_r3",
            "a_hit", "a_atk2", "a_atk3", "a_use", "a_dodge",
            "a_roulette", "a_godhand", "a_turn", "a_taunt", "a_map", "a_pause",
            "b_zone", "b_radar", "b_hit", "b_atk2", "b_atk3", "b_use",
            "b_turn", "b_taunt", "b_roulette", "b_godhand", "b_pause",
            "c_hit", "c_atk2", "c_atk3", "c_use", "c_dodge", "c_hub", "c_pause",
            "a_start", "b_start", "c_start",
    };

    // Product accent (matches LauncherActivity): orange.
    static final int ACCENT = Color.rgb(255, 122, 26);
    private static final int EDIT_STROKE = Color.rgb(255, 210, 60);
    private static final int ACCENT_TEXT = Color.rgb(30, 17, 5);

    // Wedge indices for scheme C's radial hub.
    static final int WEDGE_NONE = -1;
    static final int WEDGE_UP = 0;
    static final int WEDGE_RIGHT = 1;
    static final int WEDGE_DOWN = 2;
    static final int WEDGE_LEFT = 3;

    private final float density;
    private final SharedPreferences prefs;
    private final float opacityFactor;
    private final float sizeScale;
    private final String controlStyle;

    private final Map<String, View> controls = new LinkedHashMap<>();
    private final Map<String, Anchor> anchors = new LinkedHashMap<>();
    private final Map<Button, PadBtn> padButtons = new LinkedHashMap<>();
    private final Map<Button, ActionBtn> actionButtons = new LinkedHashMap<>();
    private final Map<String, Integer> pulseGen = new HashMap<>();
    private final Handler ui = new Handler(Looper.getMainLooper());
    private boolean positionsApplied;
    private int appliedRootW;
    private int appliedRootH;
    private boolean editing;

    // The move stick's latest vector, recorded so scheme A/C's DODGE
    // pill can aim the synthetic right-stick flick.
    private float lastLeftX;
    private float lastLeftY;
    private int flickGeneration;

    // m42 auto-dash state (see feedLeftStick): 0 = armed, 1 = the
    // synthesized double-flick sequence is running, 2 = dash fired
    // and the stick is still held past the re-arm line.
    private int dashState;
    private int dashGeneration;

    private TextView fpsLabel;
    private Button editPill;
    private Button resetPill;
    private Button menuPill;
    private RadialMenuView radialMenu; // scheme C only
    private Runnable menuAction;
    private Runnable touchWakeAction;
    private MouseEventHandler mouseEventHandler;
    private boolean mouseOnUiPill;

    public interface MouseEventHandler {
        boolean onOverlayMouseEvent(MotionEvent ev);
    }

    public interface SummonActionListener {
        void onSummonAction(int action);
    }

    public interface CjActionListener {
        void onCjSwitchWeapon(int modeOrDelta);

        void onCjJump();

        void onCjFire(boolean pressed);

        void onCjReload();

        void onCjAim(boolean active);

        void onCjCycleTarget();
    }

    // Vex (Demon Summoner) dedicated Summon Command Dock (visible ONLY when Vex is active!)
    private LinearLayout summonDock;
    private TextView summonBadge;
    private TextView summonBanner;
    private Button summonBtnImp;
    private Button summonBtnClaw;
    private Button summonBtnBrute;
    private Button summonBtnDismiss;
    private SummonActionListener summonActionListener;
    private boolean summonerHudVisible = false;
    private int lastSummonStatus = -1;

    // CJ (GTA San Andreas) authentic HUD, Weapon Switch UI & GTA SA Controls (visible ONLY when CJ id=11 is active!)
    private static final String[] CJ_WEAPON_NAMES = {
            "FISTS", "BAT", "DEAGLE", "SHOTGUN", "SMG", "AK-47", "RPG"
    };
    private LinearLayout cjHudContainer;
    private TextView cjCashText;
    private CjWantedStarsView cjStarsView;
    private TextView cjAmmoText;
    private Button cjPrevWeaponBtn;
    private Button cjNextWeaponBtn;
    private CjWeaponIconView cjWeaponBox;
    private LinearLayout cjWeaponStrip;
    private final LinearLayout[] cjStripSlots = new LinearLayout[7];
    private TextView cjBannerView;
    private CjFireButtonView cjFireBtn;
    private Button cjJumpBtn;
    private Button cjAimBtn;
    private Button cjTargetBtn;
    private Button cjReloadBtn;
    private Button cjSprintBtn;
    private Button cjRollBtn;
    private CjAimReticleView cjAimReticleView;
    private CjActionListener cjActionListener;
    private boolean cjHudVisible = false;
    private boolean cjWeaponStripOpen = false;
    private boolean cjAimActive = false;
    private int cjWeaponId = 0;
    private int cjLastAmmo = -1;
    private int cjLastClip = -1;
    private int cjLastTotal = -1;
    private int cjLastStars = -1;
    private int cjLastCash = -1;
    private int cjLastBanner = -1;
    private boolean cjFireDown = false;
    private boolean cjSprintDown = false;
    private long lastStickLogMs = 0L;
    private int stickLogCount = 0;

    // Gameplay UX toggles (live-updatable from the in-game Quick Menu).
    private boolean autoDashEnabled = true;
    private boolean swipeDodgeEnabled = true;
    private boolean gamepadHidden = false;
    private boolean promptActive = false;
    private Button useButton;
    private float dodgeDownX;
    private float dodgeDownY;
    private boolean dodgeSwipeFired;

    private static final int LEFT_TOP = 0;
    private static final int LEFT_BOTTOM = 1;
    private static final int RIGHT_TOP = 2;
    private static final int RIGHT_BOTTOM = 3;
    private static final int CENTRE_TOP = 4;
    private static final int FULL_RIGHT = 5;

    private static final class Anchor {
        final int kind;
        final float mxDp;
        final float myDp;

        Anchor(int kind, float mxDp, float myDp) {
            this.kind = kind;
            this.mxDp = mxDp;
            this.myDp = myDp;
        }
    }

    // A view that can show an edit-mode look (the custom scheme views).
    interface EditableVisual {
        void setEditingVisual(boolean on);
    }

    // One native pad button plus the state its touch handling needs.
    private static final class PadBtn {
        final String controlId;
        final boolean round;
        boolean downSent;

        PadBtn(String controlId, boolean round) {
            this.controlId = controlId;
            this.round = round;
        }
    }

    // A native button that runs an action on press instead of sending
    // a pad control (the DODGE pill).
    private static final class ActionBtn {
        final Runnable action;
        boolean downSent;

        ActionBtn(Runnable action) {
            this.action = action;
        }
    }

    public TouchOverlay(Context context, SharedPreferences prefs, float opacityFactor, float sizeScale,
                        boolean fpsVisible, String controlStyle) {
        super(context);
        this.prefs = prefs;
        this.opacityFactor = opacityFactor;
        this.sizeScale = sizeScale;
        this.controlStyle = STYLE_B.equals(controlStyle) || STYLE_C.equals(controlStyle)
                ? controlStyle : STYLE_A;
        density = context.getResources().getDisplayMetrics().density;
        setClickable(false);
        BootLog.append(context, "[shell] m43: overlay clipChildren default (bisect)");

        // The move stick, shared by all three schemes (one view, one
        // persisted position). Its vector is recorded for DODGE, and
        // every value passes through the m42 auto-dash feed before it
        // reaches TouchPad (identical in all three schemes).
        StickView leftStick = new StickView(context, opacityFactor, (x, y) -> {
            lastLeftX = x;
            lastLeftY = y;
            feedLeftStick(x, y);
        });
        BootLog.append(context, "auto-dash (0.43-m42-playerperf): full forward push at y<="
                + DASH_TRIGGER_Y + " synthesizes the double-flick dash; re-arms at y>"
                + DASH_REARM_Y + "; pulse " + DASH_HOLD_MS + " ms hold / " + DASH_GAP_MS + " ms gap");
        register(ID_STICK_LEFT, leftStick, 136, 136, new Anchor(LEFT_BOTTOM, 24, 36));

        if (STYLE_B.equals(this.controlStyle))
            buildSchemeB(context, leftStick);
        else if (STYLE_C.equals(this.controlStyle))
            buildSchemeC(context, leftStick);
        else
            buildSchemeA(context);

        // The FPS label (text fed by GameActivity's poller), tucked cleanly in the top-left corner.
        fpsLabel = new TextView(context);
        fpsLabel.setText("FPS ...");
        fpsLabel.setTextSize(12);
        fpsLabel.setTypeface(android.graphics.Typeface.MONOSPACE);
        fpsLabel.setTextColor(Color.WHITE);
        GradientDrawable fpsBg = new GradientDrawable();
        fpsBg.setColor(Color.argb(160, 10, 10, 14));
        fpsBg.setCornerRadius(dp(6));
        fpsLabel.setBackground(fpsBg);
        fpsLabel.setPadding(dp(8), dp(3), dp(8), dp(3));
        fpsLabel.setVisibility(fpsVisible ? VISIBLE : GONE);
        LayoutParams fpsParams = new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT);
        fpsParams.gravity = Gravity.TOP | Gravity.START;
        fpsParams.leftMargin = dp(10);
        fpsParams.topMargin = dp(8);
        addView(fpsLabel, fpsParams);

        // EDIT / RESET: native Buttons, click-driven (they are toggles,
        // not game controls - they never write to TouchPad).
        editPill = pillButton(context, "EDIT", true);
        editPill.setOnClickListener(v -> setEditing(!editing));
        addView(editPill, new LayoutParams(dp(64 * sizeScale), dp(36 * sizeScale)));
        resetPill = pillButton(context, "RESET", false);
        resetPill.setOnClickListener(v -> resetLayout());
        resetPill.setVisibility(GONE);
        addView(resetPill, new LayoutParams(dp(76 * sizeScale), dp(36 * sizeScale)));
        menuPill = pillButton(context, "MENU", false);
        menuPill.setOnClickListener(v -> {
            if (menuAction != null)
                menuAction.run();
        });
        addView(menuPill, new LayoutParams(dp(68 * sizeScale), dp(36 * sizeScale)));

        buildSummonerDock(context);
        buildCjHudAndControls(context);

        autoDashEnabled = prefs.getBoolean(LauncherActivity.KEY_SET_AUTODASH, true);
        swipeDodgeEnabled = prefs.getBoolean(LauncherActivity.KEY_SET_SWIPEDODGE, true);
        View u = controls.get("a_use");
        if (u == null)
            u = controls.get("b_use");
        if (u == null)
            u = controls.get("c_use");
        if (u instanceof Button)
            useButton = (Button) u;

        // Scheme C's radial menu rides on top of everything and never
        // takes touches itself (not clickable, no listener): the hub
        // keeps its pointer and the menu is pure drawing.
        if (STYLE_C.equals(this.controlStyle)) {
            radialMenu = new RadialMenuView(context, density, opacityFactor);
            radialMenu.setClickable(false);
            radialMenu.setVisibility(GONE);
            addView(radialMenu, new LayoutParams(
                    LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT));
        }
    }

    // ---- scheme A: Brawler Clean ------------------------------------------

    private void buildSchemeA(Context context) {
        // Specials stack on the right, under where the game draws its
        // radar: GOD HAND (solid accent) above ROULETTE.
        register("a_godhand", gameButton(context, "GOD HAND", false, "btn_r2", true, 14), 118, 46,
                new Anchor(RIGHT_TOP, 24, 118));
        register("a_roulette", gameButton(context, "ROULETTE", false, "btn_r1", false, 13), 118, 46,
                new Anchor(RIGHT_TOP, 24, 174));

        // Attack cluster, bottom-right: HIT biggest, ATK 2 above-right,
        // ATK 3 below-right, USE upper-left of the cluster.
        register("a_hit", gameButton(context, "HIT", true, "btn_square", false, 17), 80, 80,
                new Anchor(RIGHT_BOTTOM, 36, 40));
        register("a_atk2", gameButton(context, "ATK 2", true, "btn_triangle", false, 14), 62, 62,
                new Anchor(RIGHT_BOTTOM, 128, 108));
        register("a_atk3", gameButton(context, "ATK 3", true, "btn_cross", false, 14), 58, 58,
                new Anchor(RIGHT_BOTTOM, 134, 30));
        register("a_use", gameButton(context, "USE", true, "btn_circle", false, 14), 62, 62,
                new Anchor(RIGHT_BOTTOM, 216, 96));

        // The dodge: one wide pill, bottom centre-right.
        register("a_dodge", dodgeButton(context), 120, 48, new Anchor(RIGHT_BOTTOM, 250, 18));

        // TURN above the move stick (left thumb, no reach across);
        // TAUNT / MAP tiny at the top-left, under the game's HUD bars.
        register("a_turn", gameButton(context, "TURN", false, "btn_l1", false, 13), 92, 40,
                new Anchor(LEFT_BOTTOM, 36, 196));
        register("a_taunt", gameButton(context, "TAUNT", false, "btn_l2", false, 11), 64, 34,
                new Anchor(LEFT_TOP, 24, 84));
        register("a_map", gameButton(context, "MAP", false, "btn_select", false, 11), 56, 34,
                new Anchor(LEFT_TOP, 98, 84));

        // START (m41): full-size and centred on the top edge - the
        // CENTRE_TOP anchor puts the view's left edge at centre + mx,
        // so mx = -50 centres the 100dp-wide button exactly. Its
        // bottom edge (8 + 48 = 56dp) stays above the FPS label
        // (top margin 58dp), and its right edge (centre + 50dp)
        // clears the EDIT pill (centre + 94dp).
        register("a_start", gameButton(context, "START", false, "btn_start", false, 14), 100, 48,
                new Anchor(CENTRE_TOP, -50, 8));
    }

    // ---- scheme B: Gesture Evade ------------------------------------------

    private void buildSchemeB(Context context, StickView leftStick) {
        // The evade zone goes in FIRST (bottom of the scheme's
        // z-order): buttons added after it sit on top and take their
        // own touches, so flicks only ever start on empty screen.
        android.util.DisplayMetrics metrics = context.getResources().getDisplayMetrics();
        int zoneW = Math.round(metrics.widthPixels * 0.46f);
        int zoneH = metrics.heightPixels;
        EvadeZoneView zone = new EvadeZoneView(context, density, opacityFactor,
                (x, y) -> flickRightStick(x, y));
        controls.put("b_zone", zone);
        anchors.put("b_zone", new Anchor(FULL_RIGHT, 0, 0));
        addView(zone, new LayoutParams(zoneW, zoneH));

        // Attack trio + USE, same cluster shape as A but floated up to
        // leave the bottom row for the specials.
        register("b_hit", gameButton(context, "HIT", true, "btn_square", false, 17), 80, 80,
                new Anchor(RIGHT_BOTTOM, 36, 110));
        register("b_atk2", gameButton(context, "ATK 2", true, "btn_triangle", false, 14), 62, 62,
                new Anchor(RIGHT_BOTTOM, 140, 168));
        register("b_atk3", gameButton(context, "ATK 3", true, "btn_cross", false, 14), 58, 58,
                new Anchor(RIGHT_BOTTOM, 140, 96));
        register("b_use", gameButton(context, "USE", true, "btn_circle", false, 14), 62, 62,
                new Anchor(RIGHT_BOTTOM, 222, 158));

        // Bottom row of specials: TAUNT / ROULETTE / GOD HAND.
        register("b_godhand", gameButton(context, "GOD HAND", false, "btn_r2", true, 13), 118, 46,
                new Anchor(RIGHT_BOTTOM, 16, 16));
        register("b_roulette", gameButton(context, "ROULETTE", false, "btn_r1", false, 12), 112, 46,
                new Anchor(RIGHT_BOTTOM, 146, 16));
        register("b_taunt", gameButton(context, "TAUNT", false, "btn_l2", false, 12), 92, 46,
                new Anchor(RIGHT_BOTTOM, 270, 16));

        register("b_turn", gameButton(context, "TURN", false, "btn_l1", false, 13), 92, 40,
                new Anchor(LEFT_BOTTOM, 36, 196));
        // START (m41): the same full-size top-centre button as A/C.
        // It is registered after the evade zone, so it sits above the
        // zone in z-order and consumes its own touches exactly like
        // B's other buttons - a tap on START can never start a flick,
        // and the top-centre spot is outside the flick area in play.
        register("b_start", gameButton(context, "START", false, "btn_start", false, 14), 100, 48,
                new Anchor(CENTRE_TOP, -50, 8));

        // Map = tap the top-right corner, where the game draws its
        // radar. A transparent target layered there (draws itself
        // only in edit mode); a tap pulses SELECT.
        RadarTapView radar = new RadarTapView(context, density, opacityFactor,
                () -> pulseControl("btn_select"));
        register("b_radar", radar, 96, 96, new Anchor(RIGHT_TOP, 16, 10));
    }

    // ---- scheme C: Radial Pro ----------------------------------------------

    private void buildSchemeC(Context context, StickView leftStick) {
        // The 180 turn hides in the stick: a quick tap on the knob
        // (short touch, knob barely moved) pulses L1.
        leftStick.setTapAction(() -> pulseControl("btn_l1"));

        // The SPECIAL hub, right side: hold + swipe to a wedge.
        SpecialHubView hub = new SpecialHubView(context, density, opacityFactor, new SpecialHubView.HubListener() {
            @Override
            public void onHubDown(float centreX, float centreY) {
                if (radialMenu != null)
                    radialMenu.showAt(centreX, centreY);
            }

            @Override
            public void onHubDirection(int wedge) {
                if (radialMenu != null)
                    radialMenu.setSelected(wedge);
            }

            @Override
            public void onHubRelease(int wedge) {
                if (radialMenu != null)
                    radialMenu.hideMenu();
                if (wedge != WEDGE_NONE)
                    pulseControl(wedgeControl(wedge));
            }
        });
        register("c_hub", hub, 96, 96, new Anchor(RIGHT_BOTTOM, 96, 96));

        // Fight buttons on the right-thumb arc around the hub.
        register("c_hit", gameButton(context, "HIT", true, "btn_square", false, 17), 78, 78,
                new Anchor(RIGHT_BOTTOM, 196, 52));
        register("c_atk2", gameButton(context, "ATK 2", true, "btn_triangle", false, 14), 62, 62,
                new Anchor(RIGHT_BOTTOM, 24, 205));
        register("c_atk3", gameButton(context, "ATK 3", true, "btn_cross", false, 14), 58, 58,
                new Anchor(RIGHT_BOTTOM, 20, 20));
        register("c_use", gameButton(context, "USE", true, "btn_circle", false, 14), 62, 62,
                new Anchor(RIGHT_BOTTOM, 212, 168));

        register("c_dodge", dodgeButton(context), 120, 48, new Anchor(RIGHT_BOTTOM, 300, 16));
        // START (m41): the same full-size top-centre button as A/B,
        // far from the SPECIAL hub and the fight arc (bottom-right).
        register("c_start", gameButton(context, "START", false, "btn_start", false, 14), 100, 48,
                new Anchor(CENTRE_TOP, -50, 8));
    }

    private static String wedgeControl(int wedge) {
        switch (wedge) {
            case WEDGE_UP:
                return "btn_r1";    // ROULETTE
            case WEDGE_RIGHT:
                return "btn_r2";    // GOD HAND
            case WEDGE_DOWN:
                return "btn_l2";    // TAUNT
            case WEDGE_LEFT:
                return "btn_select"; // MAP
            default:
                return null;
        }
    }

    public String styleName() {
        if (STYLE_B.equals(controlStyle))
            return "Gesture Evade (B)";
        if (STYLE_C.equals(controlStyle))
            return "Radial Pro (C)";
        return "Brawler Clean (A)";
    }

    // ---- synthetic input: dodges, tap pulses, auto-dash ------------------

    // m42 auto-dash tuning constants - the only knobs for dash feel,
    // all in one place for the post-device-test adjustment. Forward is
    // NEGATIVE y in this stack (StickView passes screen coordinates
    // straight through; TouchPad derives DPAD_UP from y < -0.55).
    // Trigger: the forward axis reaches 85% of full travel - a real
    // committed push, never a walking tilt (walking lives well above
    // this line), and within about 32 degrees of straight forward.
    private static final float DASH_TRIGGER_Y = -0.85f;
    // Re-arm: the dash can fire again only after the stick eases back
    // above 40% forward travel. The gap between the two lines is the
    // hysteresis that keeps one held push at exactly one dash.
    private static final float DASH_REARM_Y = -0.40f;
    // One synthesized flick: full forward held for 90 ms, then a
    // 70 ms return to neutral before the next flick. Both are several
    // game frames long, so the port's per-frame pad polling cannot
    // miss an edge; the whole double-flick takes 320 ms, the shape of
    // a fast physical double flick.
    private static final long DASH_HOLD_MS = 90;
    private static final long DASH_GAP_MS = 70;

    // Every move-stick value from the (shared) StickView passes
    // through here before TouchPad. Normal values forward untouched;
    // a crossing of the trigger line runs the dash sequence:
    //
    //   t=0          neutral (the return the first flick needs)
    //   t=GAP        full forward (flick 1)
    //   t=GAP+HOLD   neutral (the return between flicks)
    //   t=2*GAP+HOLD full forward (flick 2)
    //   t=2*(GAP+HOLD) the player's live value again - still held
    //                  forward, so the run the dash started continues
    //
    // Synthesizing BOTH flicks (instead of counting the player's own
    // push as flick 1) makes the trigger independent of how fast the
    // player pushed: a slow ease to full forward dashes exactly like a
    // fast shove. While the sequence runs, an ease-off past the
    // re-arm line aborts it instantly and hands the stream back. The
    // x axis always follows the player's live value, so a diagonal
    // full push dashes diagonally. Only the left stick is written -
    // the dodge synthetics (right stick, all schemes) and the button
    // pulses share no state with this machine and cannot be disturbed
    // by it. In edit mode the machine stands down and values forward
    // raw (TouchPad drops them anyway while dragging).
    private void feedLeftStick(float x, float y) {
        if (Math.abs(x) > 0.15f || Math.abs(y) > 0.15f) {
            long now = android.os.SystemClock.uptimeMillis();
            if (stickLogCount < 4 || (now - lastStickLogMs) >= 1500L) {
                lastStickLogMs = now;
                stickLogCount++;
                android.util.Log.i("GodHandStick",
                        String.format(java.util.Locale.US, "touch-stick x=%.2f y=%.2f edit=%b dash=%d",
                                x, y, TouchPad.isEditing(), dashState));
            }
        }
        if (TouchPad.isEditing() || !autoDashEnabled) {
            dashState = 0;
            ++dashGeneration;
            TouchPad.setLeftStick(x, y);
            return;
        }
        if (dashState == 1) {
            if (y > DASH_REARM_Y) {
                // Released or eased off mid-sequence: abort, hand the
                // stream straight back to the player.
                ++dashGeneration;
                dashState = 0;
                TouchPad.setLeftStick(x, y);
            }
            return; // otherwise the scheduled steps own the output
        }
        if (dashState == 2 && y > DASH_REARM_Y)
            dashState = 0; // held dash ended: re-arm for the next push
        if (dashState == 0 && y <= DASH_TRIGGER_Y) {
            startDashSequence();
            return;
        }
        TouchPad.setLeftStick(x, y);
    }

    private void startDashSequence() {
        dashState = 1;
        final int gen = ++dashGeneration;
        TouchPad.setLeftStick(lastLeftX, 0f);
        ui.postDelayed(() -> {
            if (gen == dashGeneration)
                TouchPad.setLeftStick(lastLeftX, -1f);
        }, DASH_GAP_MS);
        ui.postDelayed(() -> {
            if (gen == dashGeneration)
                TouchPad.setLeftStick(lastLeftX, 0f);
        }, DASH_GAP_MS + DASH_HOLD_MS);
        ui.postDelayed(() -> {
            if (gen == dashGeneration)
                TouchPad.setLeftStick(lastLeftX, -1f);
        }, 2 * DASH_GAP_MS + DASH_HOLD_MS);
        ui.postDelayed(() -> {
            if (gen == dashGeneration) {
                dashState = 2;
                TouchPad.setLeftStick(lastLeftX, lastLeftY);
            }
        }, 2 * (DASH_GAP_MS + DASH_HOLD_MS));
    }

    // A dodge is a right-stick flick: hold the direction for ~80 ms
    // (snappy enough for consecutive backflip/slip chains), then centre.
    private void flickRightStick(float x, float y) {
        final int gen = ++flickGeneration;
        TouchPad.setRightStick(x, y);
        ui.postDelayed(() -> {
            if (gen == flickGeneration)
                TouchPad.setRightStick(0f, 0f);
        }, 80);
    }

    // Scheme A/C DODGE pill: direction from the move stick at the tap;
    // a centred stick backflips (the dodge-in-place case).
    private void dodgeFromStick() {
        float x = lastLeftX;
        float y = lastLeftY;
        if (Math.hypot(x, y) < 0.35f) {
            flickRightStick(0f, 1f);
        } else if (Math.abs(x) >= Math.abs(y)) {
            flickRightStick(Math.signum(x), 0f);
        } else {
            flickRightStick(0f, Math.signum(y));
        }
    }

    // A momentary press of a pad control (~140 ms): radar taps, hub
    // wedges, stick-knob taps. Generation-guarded per control so a
    // fast re-tap never gets cut by the previous tap's release.
    private void pulseControl(final String controlId) {
        if (controlId == null)
            return;
        Integer current = pulseGen.get(controlId);
        final int gen = (current == null ? 0 : current) + 1;
        pulseGen.put(controlId, gen);
        TouchPad.setTouchControl(controlId, true);
        ui.postDelayed(() -> {
            Integer now = pulseGen.get(controlId);
            if (now != null && now == gen)
                TouchPad.setTouchControl(controlId, false);
        }, 140);
    }

    @Override
    protected void onDetachedFromWindow() {
        ui.removeCallbacksAndMessages(null);
        ++dashGeneration; // any dash step still queued is dead with the window
        dashState = 0;
        if (radialMenu != null)
            radialMenu.hideMenu();
        super.onDetachedFromWindow();
    }

    // ---- native button construction --------------------------------------

    private int alpha(int base) {
        return Math.round(base * opacityFactor);
    }

    // The shared button look: dark translucent fill with a light rim;
    // while the framework pressed state is on, the accent fills it.
    // Accent buttons (GOD HAND) sit solid-orange and darken on press.
    // In edit mode a pad button's rim turns amber (draggable look).
    private StateListDrawable buttonBackground(boolean round, boolean editingLook, boolean accentFill) {
        GradientDrawable normal = new GradientDrawable();
        if (round)
            normal.setShape(GradientDrawable.OVAL);
        else
            normal.setCornerRadius(dp(18));
        if (accentFill) {
            normal.setColor(Color.argb(alpha(235), Color.red(ACCENT), Color.green(ACCENT), Color.blue(ACCENT)));
            normal.setStroke(dp(2), Color.argb(alpha(255), 255, 255, 255));
        } else {
            normal.setColor(Color.argb(alpha(135), 13, 14, 20));
            normal.setStroke(dp(editingLook ? 3 : 2),
                    editingLook ? EDIT_STROKE : Color.argb(alpha(215), 255, 255, 255));
        }
        GradientDrawable pressed = new GradientDrawable();
        if (round)
            pressed.setShape(GradientDrawable.OVAL);
        else
            pressed.setCornerRadius(dp(18));
        if (accentFill) {
            pressed.setColor(Color.argb(alpha(255), 190, 84, 10));
            pressed.setStroke(dp(2), Color.WHITE);
        } else {
            pressed.setColor(Color.argb(alpha(225), Color.red(ACCENT), Color.green(ACCENT), Color.blue(ACCENT)));
            pressed.setStroke(dp(2), Color.argb(alpha(255), 255, 255, 255));
        }
        StateListDrawable states = new StateListDrawable();
        states.addState(new int[]{android.R.attr.state_pressed}, pressed);
        states.addState(StateSet.WILD_CARD, normal);
        return states;
    }

    // A labelled game button: sends the given PadMapping touch control
    // for as long as it is held, exactly like m39's buttons.
    private Button gameButton(Context context, String label, boolean round, String controlId,
                              boolean accentFill, float textSizeSp) {
        Button b = new Button(context);
        b.setText(label);
        b.setTextColor(accentFill ? ACCENT_TEXT : Color.WHITE);
        b.setTextSize(textSizeSp);
        b.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
        b.setAllCaps(false);
        b.setPadding(0, 0, 0, 0);
        b.setMinWidth(0);
        b.setMinHeight(0);
        b.setMinimumWidth(0);
        b.setMinimumHeight(0);
        PadBtn pad = new PadBtn(controlId, round);
        padButtons.put(b, pad);
        b.setBackground(buttonBackground(round, false, accentFill));
        b.setOnTouchListener(gameTouchListener);
        return b;
    }

    // The DODGE pill: looks like a game button but fires the synthetic
    // flick instead of holding a control.
    private Button dodgeButton(Context context) {
        Button b = new Button(context);
        b.setText("DODGE");
        b.setTextColor(Color.WHITE);
        b.setTextSize(15);
        b.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
        b.setAllCaps(false);
        b.setPadding(0, 0, 0, 0);
        b.setMinWidth(0);
        b.setMinHeight(0);
        b.setMinimumWidth(0);
        b.setMinimumHeight(0);
        actionButtons.put(b, new ActionBtn(this::dodgeFromStick));
        b.setBackground(buttonBackground(false, false, false));
        b.setOnTouchListener(actionTouchListener);
        return b;
    }

    private Button pillButton(Context context, String label, boolean accent) {
        Button b = new Button(context);
        b.setText(label);
        b.setTextSize(12);
        b.setAllCaps(false);
        b.setTextColor(Color.WHITE);
        b.setPadding(0, 0, 0, 0);
        b.setMinWidth(0);
        b.setMinHeight(0);
        b.setMinimumWidth(0);
        b.setMinimumHeight(0);
        GradientDrawable normal = new GradientDrawable();
        normal.setCornerRadius(dp(18));
        normal.setColor(accent ? ACCENT : Color.argb(alpha(150), 30, 31, 38));
        normal.setStroke(dp(2), Color.argb(alpha(230), 255, 255, 255));
        GradientDrawable pressed = new GradientDrawable();
        pressed.setCornerRadius(dp(18));
        pressed.setColor(Color.rgb(190, 84, 10));
        pressed.setStroke(dp(2), Color.WHITE);
        StateListDrawable states = new StateListDrawable();
        states.addState(new int[]{android.R.attr.state_pressed}, pressed);
        states.addState(StateSet.WILD_CARD, normal);
        b.setBackground(states);
        return b;
    }

    // Press/release for every pad button. A Button only ever receives
    // the pointers that land on it, so multi-touch across buttons works
    // view-by-view exactly as the old custom views did; downSent guards
    // against a duplicate DOWN re-sending the press.
    private final OnTouchListener gameTouchListener = new OnTouchListener() {
        @Override
        public boolean onTouch(View view, MotionEvent event) {
            PadBtn pad = padButtons.get(view);
            if (pad == null)
                return false;
            Button b = (Button) view;
            switch (event.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    if (!pad.downSent) {
                        pad.downSent = true;
                        b.setPressed(true);
                        b.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
                        TouchPad.setTouchControl(pad.controlId, true);
                    }
                    return true;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    if (pad.downSent) {
                        pad.downSent = false;
                        b.setPressed(false);
                        TouchPad.setTouchControl(pad.controlId, false);
                    }
                    return true;
                default:
                    return true;
            }
        }
    };

    // Press handling for action buttons (DODGE):
    // When swipeDodgeEnabled is ON, dragging >= 18dp off DODGE fires an instant
    // 4-way directional evade (Up=Duck, Down=Backflip, Left/Right=Side Slip)
    // independent of the left move stick; a quick tap falls back to dodgeFromStick().
    private final OnTouchListener actionTouchListener = new OnTouchListener() {
        @Override
        public boolean onTouch(View view, MotionEvent event) {
            ActionBtn action = actionButtons.get(view);
            if (action == null)
                return false;
            Button b = (Button) view;
            switch (event.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    if (!action.downSent) {
                        action.downSent = true;
                        b.setPressed(true);
                        b.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
                        dodgeDownX = event.getRawX();
                        dodgeDownY = event.getRawY();
                        dodgeSwipeFired = false;
                        if (!swipeDodgeEnabled) {
                            dodgeSwipeFired = true;
                            action.action.run();
                        }
                    }
                    return true;
                case MotionEvent.ACTION_MOVE:
                    if (action.downSent && swipeDodgeEnabled && !dodgeSwipeFired) {
                        float dx = event.getRawX() - dodgeDownX;
                        float dy = event.getRawY() - dodgeDownY;
                        float thresh = dp(18);
                        if (Math.hypot(dx, dy) >= thresh) {
                            dodgeSwipeFired = true;
                            if (Math.abs(dx) >= Math.abs(dy)) {
                                flickRightStick(dx > 0f ? 1f : -1f, 0f);
                            } else {
                                flickRightStick(0f, dy > 0f ? 1f : -1f);
                            }
                            b.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP);
                        }
                    }
                    return true;
                case MotionEvent.ACTION_UP:
                    if (action.downSent && swipeDodgeEnabled && !dodgeSwipeFired) {
                        dodgeSwipeFired = true;
                        action.action.run();
                    }
                    action.downSent = false;
                    b.setPressed(false);
                    return true;
                case MotionEvent.ACTION_CANCEL:
                    action.downSent = false;
                    dodgeSwipeFired = false;
                    b.setPressed(false);
                    return true;
                default:
                    return true;
            }
        }
    };

    private void releaseButton(Button b) {
        PadBtn pad = padButtons.get(b);
        if (pad != null && pad.downSent) {
            pad.downSent = false;
            TouchPad.setTouchControl(pad.controlId, false);
        }
        ActionBtn action = actionButtons.get(b);
        if (action != null)
            action.downSent = false;
        b.setPressed(false);
    }

    private void register(String id, View view, float wDp, float hDp, Anchor anchor) {
        controls.put(id, view);
        anchors.put(id, anchor);
        addView(view, new LayoutParams(dp(wDp * sizeScale), dp(hDp * sizeScale)));
    }

    private int dp(float value) {
        return Math.round(value * density);
    }

    // ---- layout ----------------------------------------------------------

    @Override
    protected void onLayout(boolean changed, int left, int top, int right, int bottom) {
        super.onLayout(changed, left, top, right, bottom);
        int w = right - left;
        int h = bottom - top;
        if (w > 0 && h > 0 && (!positionsApplied || w != appliedRootW || h != appliedRootH)) {
            applyPositions();
            positionsApplied = true;
            appliedRootW = w;
            appliedRootH = h;
        }
    }

    private void applyPositions() {
        int rootW = getWidth();
        int rootH = getHeight();
        if (rootW <= 0 || rootH <= 0)
            return;
        for (Map.Entry<String, View> entry : controls.entrySet()) {
            String id = entry.getKey();
            View view = entry.getValue();
            int w = view.getLayoutParams().width;
            int h = view.getLayoutParams().height;
            int x;
            int y;
            if (prefs.contains(layoutKeyX(id))) {
                x = clamp(prefs.getInt(layoutKeyX(id), 0), 0, Math.max(0, rootW - w));
                y = clamp(prefs.getInt(layoutKeyY(id), 0), 0, Math.max(0, rootH - h));
            } else {
                Anchor anchor = anchors.get(id);
                int mx = dp(anchor.mxDp);
                int my = dp(anchor.myDp);
                switch (anchor.kind) {
                    case LEFT_BOTTOM:
                        x = mx;
                        y = rootH - my - h;
                        break;
                    case RIGHT_BOTTOM:
                        x = rootW - mx - w;
                        y = rootH - my - h;
                        break;
                    case RIGHT_TOP:
                        x = rootW - mx - w;
                        y = my;
                        break;
                    case CENTRE_TOP:
                        x = rootW / 2 + mx;
                        y = my;
                        break;
                    case FULL_RIGHT:
                        x = rootW - w;
                        y = 0;
                        break;
                    case LEFT_TOP:
                    default:
                        x = mx;
                        y = my;
                        break;
                }
            }
            view.setX(x);
            view.setY(y);
        }
        positionTopPills(rootW);
        if (summonDock != null) {
            float dockY = Math.min(dp(126), Math.max(dp(84), rootH * 0.31f));
            summonDock.setX(dp(16));
            summonDock.setY(dockY);
            if (summonBanner != null) {
                summonBanner.setX(dp(16));
                summonBanner.setY(dockY + dp(40));
            }
        }
        layoutCjControls(rootW, rootH);
    }

    private Button makeSummonDockBtn(Context context, String label, int strokeColor, int action) {
        Button b = new Button(context);
        b.setText(label);
        b.setTextSize(11);
        b.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
        b.setTextColor(Color.WHITE);
        b.setAllCaps(false);
        b.setPadding(dp(7), 0, dp(7), 0);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        b.setMinHeight(0);
        b.setMinimumHeight(0);

        GradientDrawable normal = new GradientDrawable();
        normal.setColor(Color.argb(190, 20, 15, 24));
        normal.setCornerRadius(dp(8));
        normal.setStroke(dp(1), Color.argb(150, Color.red(strokeColor), Color.green(strokeColor), Color.blue(strokeColor)));

        GradientDrawable selected = new GradientDrawable();
        selected.setColor(Color.argb(228, Color.red(strokeColor), Color.green(strokeColor), Color.blue(strokeColor)));
        selected.setCornerRadius(dp(8));
        selected.setStroke(dp(2.5f), Color.rgb(255, 246, 196));

        GradientDrawable pressed = new GradientDrawable();
        pressed.setColor(strokeColor);
        pressed.setCornerRadius(dp(8));
        pressed.setStroke(dp(2), Color.WHITE);

        StateListDrawable bg = new StateListDrawable();
        bg.addState(new int[]{android.R.attr.state_pressed}, pressed);
        bg.addState(new int[]{android.R.attr.state_selected}, selected);
        bg.addState(StateSet.WILD_CARD, normal);
        b.setBackground(bg);

        b.setOnClickListener(v -> {
            v.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
            if (summonActionListener != null)
                summonActionListener.onSummonAction(action);
        });
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT, dp(30));
        lp.leftMargin = dp(4);
        b.setLayoutParams(lp);
        return b;
    }

    private void buildSummonerDock(Context context) {
        summonDock = new LinearLayout(context);
        summonDock.setOrientation(LinearLayout.HORIZONTAL);
        summonDock.setGravity(Gravity.CENTER_VERTICAL);
        summonDock.setPadding(dp(6), dp(3), dp(6), dp(3));
        GradientDrawable dockBg = new GradientDrawable();
        dockBg.setColor(Color.argb(188, 14, 10, 18));
        dockBg.setCornerRadius(dp(10));
        dockBg.setStroke(dp(1), Color.argb(200, 196, 48, 56));
        summonDock.setBackground(dockBg);
        summonDock.setVisibility(GONE);

        summonBadge = new TextView(context);
        summonBadge.setText("0/2");
        summonBadge.setTextSize(11);
        summonBadge.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
        summonBadge.setTextColor(Color.rgb(245, 206, 112));
        summonBadge.setPadding(dp(4), 0, dp(3), 0);
        summonDock.addView(summonBadge);

        summonBtnImp = makeSummonDockBtn(context, "IMP", Color.rgb(52, 220, 118), 1);
        summonBtnClaw = makeSummonDockBtn(context, "CLAW", Color.rgb(180, 108, 255), 2);
        summonBtnBrute = makeSummonDockBtn(context, "BRUTE", Color.rgb(240, 72, 62), 3);
        summonBtnDismiss = makeSummonDockBtn(context, "X", Color.rgb(225, 174, 78), -1);
        summonDock.addView(summonBtnImp);
        summonDock.addView(summonBtnClaw);
        summonDock.addView(summonBtnBrute);
        summonDock.addView(summonBtnDismiss);

        addView(summonDock, new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT));

        summonBanner = new TextView(context);
        summonBanner.setText("");
        summonBanner.setTextSize(11);
        summonBanner.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
        summonBanner.setTextColor(Color.WHITE);
        summonBanner.setPadding(dp(8), dp(2), dp(8), dp(2));
        GradientDrawable banBg = new GradientDrawable();
        banBg.setColor(Color.argb(210, 170, 28, 38));
        banBg.setCornerRadius(dp(7));
        banBg.setStroke(dp(1), Color.rgb(255, 210, 100));
        summonBanner.setBackground(banBg);
        summonBanner.setVisibility(GONE);
        addView(summonBanner, new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT));
    }

    public void setSummonActionListener(SummonActionListener listener) {
        this.summonActionListener = listener;
    }

    public void setSummonerHudVisible(boolean visible) {
        this.summonerHudVisible = visible;
        if (visible)
            this.lastSummonStatus = -1;
        if (summonDock != null)
            summonDock.setVisibility(visible ? VISIBLE : GONE);
        if (summonBanner != null && !visible)
            summonBanner.setVisibility(GONE);
    }

    private static void styleSummonTierBtn(Button b, boolean selected, float readyAlpha) {
        if (b == null)
            return;
        b.setSelected(selected);
        b.setAlpha(selected ? readyAlpha : (readyAlpha * 0.62f));
        b.setTextColor(selected ? Color.WHITE : Color.argb(210, 215, 218, 228));
        float scale = selected ? 1.07f : 1.0f;
        b.setScaleX(scale);
        b.setScaleY(scale);
    }

    public void updateSummonerStatus(int packed) {
        if (!summonerHudVisible || summonDock == null || packed == lastSummonStatus)
            return;
        lastSummonStatus = packed;
        int active = packed & 0xF;
        int max = (packed >>> 4) & 0xF;
        if (max == 0) max = 2;
        int cdDeci = (packed >>> 8) & 0xFF;
        int tier = (packed >>> 16) & 0xF;
        if (tier < 1 || tier > 3) tier = 1;
        boolean loading = (packed & (1 << 20)) != 0;
        boolean phantomReady = (packed & (1 << 21)) != 0;
        boolean critFlash = (packed & (1 << 22)) != 0;
        boolean summonFlash = (packed & (1 << 23)) != 0;

        if (loading) {
            summonBadge.setText("LOAD");
            summonBadge.setTextColor(Color.rgb(255, 200, 90));
        } else if (cdDeci > 0) {
            summonBadge.setText(String.format(java.util.Locale.US, "%d/%d %.1fs", active, max, cdDeci / 10.0f));
            summonBadge.setTextColor(Color.rgb(220, 165, 130));
        } else {
            summonBadge.setText(active + "/" + max);
            summonBadge.setTextColor(active > 0 ? Color.rgb(120, 255, 168) : Color.rgb(245, 206, 112));
        }
        float readyAlpha = (cdDeci > 0 || loading) ? 0.68f : 1.0f;
        styleSummonTierBtn(summonBtnImp, tier == 1, readyAlpha);
        styleSummonTierBtn(summonBtnClaw, tier == 2, readyAlpha);
        styleSummonTierBtn(summonBtnBrute, tier == 3, readyAlpha);
        summonBtnDismiss.setAlpha(active > 0 ? 1.0f : 0.45f);

        if (critFlash) {
            summonBanner.setText("SOUL CRIT!");
            summonBanner.setTextColor(Color.rgb(255, 232, 128));
            summonBanner.setVisibility(VISIBLE);
        } else if (summonFlash) {
            summonBanner.setText("DEMON SUMMONED (" + active + "/" + max + ")");
            summonBanner.setTextColor(Color.rgb(255, 195, 195));
            summonBanner.setVisibility(VISIBLE);
        } else if (phantomReady) {
            summonBanner.setText("PHANTOM COUNTER READY!");
            summonBanner.setTextColor(Color.rgb(168, 240, 255));
            summonBanner.setVisibility(VISIBLE);
        } else {
            summonBanner.setVisibility(GONE);
        }
    }

    // ---- CJ (GTA San Andreas) HUD, Weapon Switch UI & GTA SA Controls -------

    private static final int CJ_GROVE_GREEN = Color.rgb(56, 176, 74);
    private static final int CJ_GROVE_BRIGHT = Color.rgb(86, 224, 106);

    private Button makeCjMiniNavBtn(Context context, String label, int delta) {
        Button b = new Button(context);
        b.setText(label);
        b.setTextSize(14);
        b.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
        b.setTextColor(Color.WHITE);
        b.setAllCaps(false);
        b.setPadding(0, 0, 0, 0);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        b.setMinHeight(0);
        b.setMinimumHeight(0);

        GradientDrawable normal = new GradientDrawable();
        normal.setColor(Color.argb(195, 12, 16, 14));
        normal.setCornerRadius(dp(8));
        normal.setStroke(dp(1.5f), Color.argb(210, 235, 240, 235));

        GradientDrawable pressed = new GradientDrawable();
        pressed.setColor(CJ_GROVE_GREEN);
        pressed.setCornerRadius(dp(8));
        pressed.setStroke(dp(2), Color.WHITE);

        StateListDrawable bg = new StateListDrawable();
        bg.addState(new int[]{android.R.attr.state_pressed}, pressed);
        bg.addState(StateSet.WILD_CARD, normal);
        b.setBackground(bg);

        b.setOnClickListener(v -> {
            v.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
            if (cjActionListener != null)
                cjActionListener.onCjSwitchWeapon(delta);
        });
        return b;
    }

    private Button makeCjTouchPill(Context context, String label, boolean round, int strokeColor) {
        Button b = new Button(context);
        b.setText(label);
        b.setTextSize(round ? 11 : 12);
        b.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
        b.setTextColor(Color.WHITE);
        b.setAllCaps(false);
        b.setPadding(0, 0, 0, 0);
        b.setMinWidth(0);
        b.setMinimumWidth(0);
        b.setMinHeight(0);
        b.setMinimumHeight(0);

        GradientDrawable normal = new GradientDrawable();
        if (round)
            normal.setShape(GradientDrawable.OVAL);
        else
            normal.setCornerRadius(dp(14));
        normal.setColor(Color.argb(alpha(165), 14, 20, 16));
        normal.setStroke(dp(2), Color.argb(alpha(230),
                Color.red(strokeColor), Color.green(strokeColor), Color.blue(strokeColor)));

        GradientDrawable pressed = new GradientDrawable();
        if (round)
            pressed.setShape(GradientDrawable.OVAL);
        else
            pressed.setCornerRadius(dp(14));
        pressed.setColor(Color.argb(alpha(235),
                Color.red(strokeColor), Color.green(strokeColor), Color.blue(strokeColor)));
        pressed.setStroke(dp(2), Color.WHITE);

        StateListDrawable bg = new StateListDrawable();
        bg.addState(new int[]{android.R.attr.state_pressed}, pressed);
        bg.addState(StateSet.WILD_CARD, normal);
        b.setBackground(bg);
        return b;
    }

    private void buildCjHudAndControls(Context context) {
        // 1. Top-Right Classic GTA San Andreas HUD Container
        cjHudContainer = new LinearLayout(context);
        cjHudContainer.setOrientation(LinearLayout.HORIZONTAL);
        cjHudContainer.setGravity(Gravity.CENTER_VERTICAL);
        cjHudContainer.setPadding(dp(8), dp(4), dp(8), dp(4));
        GradientDrawable hudBg = new GradientDrawable();
        hudBg.setColor(Color.argb(150, 8, 10, 10));
        hudBg.setCornerRadius(dp(12));
        hudBg.setStroke(dp(1), Color.argb(140, 86, 224, 106));
        cjHudContainer.setBackground(hudBg);
        cjHudContainer.setVisibility(GONE);

        // Left info column: Cash ($00000000), Wanted Stars, Weapon & Ammo readout
        LinearLayout infoCol = new LinearLayout(context);
        infoCol.setOrientation(LinearLayout.VERTICAL);
        infoCol.setGravity(Gravity.END);
        LinearLayout.LayoutParams infoLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        infoLp.rightMargin = dp(8);
        infoCol.setLayoutParams(infoLp);

        cjCashText = new TextView(context);
        cjCashText.setText("$00000000");
        cjCashText.setTextSize(15);
        cjCashText.setTypeface(android.graphics.Typeface.MONOSPACE, android.graphics.Typeface.BOLD);
        cjCashText.setTextColor(CJ_GROVE_BRIGHT);
        cjCashText.setShadowLayer(3f, 1.5f, 1.5f, Color.BLACK);
        infoCol.addView(cjCashText);

        cjStarsView = new CjWantedStarsView(context, density);
        LinearLayout.LayoutParams starsLp = new LinearLayout.LayoutParams(dp(96), dp(14));
        starsLp.topMargin = dp(1);
        starsLp.bottomMargin = dp(2);
        cjStarsView.setLayoutParams(starsLp);
        infoCol.addView(cjStarsView);

        cjAmmoText = new TextView(context);
        cjAmmoText.setText("FISTS");
        cjAmmoText.setTextSize(11);
        cjAmmoText.setTypeface(android.graphics.Typeface.MONOSPACE, android.graphics.Typeface.BOLD);
        cjAmmoText.setTextColor(Color.WHITE);
        cjAmmoText.setShadowLayer(2.5f, 1f, 1f, Color.BLACK);
        infoCol.addView(cjAmmoText);

        cjHudContainer.addView(infoCol);

        // Right weapon switcher: <  [Weapon Box]  >
        cjPrevWeaponBtn = makeCjMiniNavBtn(context, "<", -1);
        LinearLayout.LayoutParams navLpL = new LinearLayout.LayoutParams(dp(28), dp(46));
        navLpL.rightMargin = dp(4);
        cjHudContainer.addView(cjPrevWeaponBtn, navLpL);

        cjWeaponBox = new CjWeaponIconView(context, density, true);
        cjWeaponBox.setOnClickListener(v -> {
            v.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
            toggleCjWeaponStrip(!cjWeaponStripOpen);
        });
        LinearLayout.LayoutParams boxLp = new LinearLayout.LayoutParams(dp(54), dp(54));
        cjHudContainer.addView(cjWeaponBox, boxLp);

        cjNextWeaponBtn = makeCjMiniNavBtn(context, ">", -2);
        LinearLayout.LayoutParams navLpR = new LinearLayout.LayoutParams(dp(28), dp(46));
        navLpR.leftMargin = dp(4);
        cjHudContainer.addView(cjNextWeaponBtn, navLpR);

        LayoutParams hudLp = new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT);
        hudLp.gravity = Gravity.TOP | Gravity.END;
        hudLp.rightMargin = dp(10);
        hudLp.topMargin = dp(6);
        addView(cjHudContainer, hudLp);

        // 2. Quick Weapon Wheel / Strip (7 slots, toggles on tapping Weapon Box)
        cjWeaponStrip = new LinearLayout(context);
        cjWeaponStrip.setOrientation(LinearLayout.HORIZONTAL);
        cjWeaponStrip.setGravity(Gravity.CENTER_VERTICAL);
        cjWeaponStrip.setPadding(dp(4), dp(4), dp(4), dp(4));
        GradientDrawable stripBg = new GradientDrawable();
        stripBg.setColor(Color.argb(225, 10, 13, 12));
        stripBg.setCornerRadius(dp(12));
        stripBg.setStroke(dp(1.5f), CJ_GROVE_BRIGHT);
        cjWeaponStrip.setBackground(stripBg);
        cjWeaponStrip.setVisibility(GONE);

        for (int i = 0; i < 7; i++) {
            final int slot = i;
            LinearLayout cell = new LinearLayout(context);
            cell.setOrientation(LinearLayout.VERTICAL);
            cell.setGravity(Gravity.CENTER);
            cell.setPadding(dp(3), dp(3), dp(3), dp(3));

            CjWeaponIconView miniIcon = new CjWeaponIconView(context, density, false);
            miniIcon.setWeaponId(slot);
            cell.addView(miniIcon, new LinearLayout.LayoutParams(dp(34), dp(30)));

            TextView lbl = new TextView(context);
            lbl.setText(CJ_WEAPON_NAMES[slot]);
            lbl.setTextSize(8f);
            lbl.setSingleLine(true);
            lbl.setMaxLines(1);
            lbl.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
            lbl.setTextColor(Color.WHITE);
            lbl.setGravity(Gravity.CENTER);
            cell.addView(lbl);

            cell.setOnClickListener(v -> {
                v.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
                toggleCjWeaponStrip(false);
                if (cjActionListener != null)
                    cjActionListener.onCjSwitchWeapon(slot);
            });

            LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(dp(50), LayoutParams.WRAP_CONTENT);
            if (i > 0)
                clp.leftMargin = dp(3);
            cjWeaponStrip.addView(cell, clp);
            cjStripSlots[i] = cell;
        }
        refreshCjStripHighlight();

        LayoutParams stripLp = new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT);
        stripLp.gravity = Gravity.TOP | Gravity.END;
        stripLp.rightMargin = dp(10);
        stripLp.topMargin = dp(74);
        addView(cjWeaponStrip, stripLp);

        // 3. GTA San Andreas Micro-Banner (GROVE STREET!, HESOYAM!, RELOADING..., RESPECT +, WASTED)
        cjBannerView = new TextView(context);
        cjBannerView.setText("");
        cjBannerView.setTextSize(15);
        cjBannerView.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
        cjBannerView.setTextColor(CJ_GROVE_BRIGHT);
        cjBannerView.setShadowLayer(4f, 2f, 2f, Color.BLACK);
        cjBannerView.setPadding(dp(14), dp(4), dp(14), dp(4));
        GradientDrawable banBg = new GradientDrawable();
        banBg.setColor(Color.argb(195, 8, 10, 10));
        banBg.setCornerRadius(dp(10));
        banBg.setStroke(dp(1.5f), CJ_GROVE_BRIGHT);
        cjBannerView.setBackground(banBg);
        cjBannerView.setVisibility(GONE);
        LayoutParams banLp = new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT);
        banLp.gravity = Gravity.TOP | Gravity.CENTER_HORIZONTAL;
        banLp.topMargin = dp(60);
        addView(cjBannerView, banLp);

        // 4. GTA San Andreas Touch Controls (JUMP, FIRE/ATTACK, RELOAD, SPRINT, ROLL)
        cjFireBtn = new CjFireButtonView(context, density, opacityFactor);
        cjFireBtn.setVisibility(GONE);
        cjFireBtn.setOnTouchListener((v, ev) -> {
            switch (ev.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    if (!cjFireDown) {
                        cjFireDown = true;
                        cjFireBtn.setPressedVisual(true);
                        v.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
                        if (cjActionListener != null)
                            cjActionListener.onCjFire(true);
                    }
                    return true;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    if (cjFireDown) {
                        cjFireDown = false;
                        cjFireBtn.setPressedVisual(false);
                        if (cjActionListener != null)
                            cjActionListener.onCjFire(false);
                    }
                    return true;
                default:
                    return true;
            }
        });
        addView(cjFireBtn, new LayoutParams(dp(64 * sizeScale), dp(64 * sizeScale)));

        cjJumpBtn = makeCjTouchPill(context, "\u2191\nJUMP", true, CJ_GROVE_BRIGHT);
        cjJumpBtn.setVisibility(GONE);
        cjJumpBtn.setOnTouchListener((v, ev) -> {
            switch (ev.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    v.setPressed(true);
                    v.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
                    if (cjActionListener != null)
                        cjActionListener.onCjJump();
                    return true;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    v.setPressed(false);
                    return true;
                default:
                    return true;
            }
        });
        addView(cjJumpBtn, new LayoutParams(dp(56 * sizeScale), dp(56 * sizeScale)));

        cjReloadBtn = makeCjTouchPill(context, "RLD", false, Color.rgb(255, 204, 68));
        cjReloadBtn.setTextSize(11);
        cjReloadBtn.setVisibility(GONE);
        cjReloadBtn.setOnClickListener(v -> {
            v.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
            if (cjActionListener != null)
                cjActionListener.onCjReload();
        });
        addView(cjReloadBtn, new LayoutParams(dp(50 * sizeScale), dp(30 * sizeScale)));

        cjAimBtn = makeCjTouchPill(context, "AIM", true, Color.rgb(255, 214, 74));
        cjAimBtn.setVisibility(GONE);
        cjAimBtn.setOnClickListener(v -> {
            v.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
            cjAimActive = !cjAimActive;
            styleCjAimButton();
            updateCjControlVisibility();
            if (cjActionListener != null)
                cjActionListener.onCjAim(cjAimActive);
        });
        addView(cjAimBtn, new LayoutParams(dp(54 * sizeScale), dp(54 * sizeScale)));

        cjTargetBtn = makeCjTouchPill(context, "TGT", false, CJ_GROVE_BRIGHT);
        cjTargetBtn.setTextSize(11);
        cjTargetBtn.setVisibility(GONE);
        cjTargetBtn.setOnClickListener(v -> {
            v.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
            if (cjActionListener != null)
                cjActionListener.onCjCycleTarget();
        });
        addView(cjTargetBtn, new LayoutParams(dp(52 * sizeScale), dp(30 * sizeScale)));

        cjSprintBtn = makeCjTouchPill(context, "SPRINT", false, CJ_GROVE_BRIGHT);
        cjSprintBtn.setVisibility(GONE);
        cjSprintBtn.setOnTouchListener((v, ev) -> {
            switch (ev.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    if (!cjSprintDown) {
                        cjSprintDown = true;
                        v.setPressed(true);
                        v.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
                        startDashSequence();
                        TouchPad.setLeftStick(lastLeftX, -1f);
                    }
                    return true;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    if (cjSprintDown) {
                        cjSprintDown = false;
                        v.setPressed(false);
                        ++dashGeneration;
                        dashState = 0;
                        TouchPad.setLeftStick(lastLeftX, lastLeftY);
                    }
                    return true;
                default:
                    return true;
            }
        });
        addView(cjSprintBtn, new LayoutParams(dp(66 * sizeScale), dp(40 * sizeScale)));

        cjRollBtn = makeCjTouchPill(context, "ROLL", false, Color.rgb(180, 210, 255));
        cjRollBtn.setVisibility(GONE);
        cjRollBtn.setOnTouchListener((v, ev) -> {
            switch (ev.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    v.setPressed(true);
                    v.performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
                    dodgeFromStick();
                    return true;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    v.setPressed(false);
                    return true;
                default:
                    return true;
            }
        });
        addView(cjRollBtn, new LayoutParams(dp(66 * sizeScale), dp(40 * sizeScale)));

        // 5. GTA San Andreas Aiming Reticle / Target Lock-On Ring (100% non-interactive!)
        cjAimReticleView = new CjAimReticleView(context, density);
        cjAimReticleView.setClickable(false);
        cjAimReticleView.setFocusable(false);
        cjAimReticleView.setVisibility(GONE);
        addView(cjAimReticleView, new LayoutParams(
                LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT));
    }

    private void styleCjAimButton() {
        if (cjAimBtn == null)
            return;
        cjAimBtn.setText(cjAimActive ? "AIM\nON" : "AIM");
        cjAimBtn.setTextSize(cjAimActive ? 10 : 12);
        GradientDrawable bg = new GradientDrawable();
        bg.setShape(GradientDrawable.OVAL);
        if (cjAimActive) {
            bg.setColor(Color.argb(alpha(225), 48, 178, 72));
            bg.setStroke(dp(2.5f), Color.rgb(255, 242, 140));
            cjAimBtn.setTextColor(Color.WHITE);
        } else {
            bg.setColor(Color.argb(alpha(165), 14, 20, 16));
            bg.setStroke(dp(2), Color.argb(alpha(230), 255, 214, 74));
            cjAimBtn.setTextColor(Color.WHITE);
        }
        cjAimBtn.setBackground(bg);
    }

    private void positionTopPills(int rootW) {
        if (rootW <= 0)
            return;
        if (menuPill != null) {
            menuPill.setX(rootW / 2f - dp(164));
            menuPill.setY(dp(14));
        }
        if (cjHudVisible) {
            // Shift EDIT & RESET left of MENU when CJ's top-right GTA SA HUD is active
            // so EDIT never overlaps the cash/stars/ammo readout on 16:9 / 18:9 screens.
            editPill.setX(Math.max(dp(10), rootW / 2f - dp(238)));
            editPill.setY(dp(14));
            resetPill.setX(Math.max(dp(10), rootW / 2f - dp(324)));
            resetPill.setY(dp(14));
        } else {
            editPill.setX(rootW / 2f + dp(94));
            editPill.setY(dp(14));
            resetPill.setX(rootW / 2f + dp(166));
            resetPill.setY(dp(14));
        }
    }

    private void layoutCjControls(int rootW, int rootH) {
        if (rootW <= 0 || rootH <= 0)
            return;
        // Anchor SPRINT & ROLL strictly to the right of leftStick so they NEVER overlap
        // or crowd the virtual analog stick on any screen aspect ratio (16:9 / 20:9) or button scale.
        int leftEdgeX = dp(24 + 136 * sizeScale) + dp(14);
        View stick = controls.get(ID_STICK_LEFT);
        if (stick != null && stick.getLayoutParams() != null) {
            leftEdgeX = Math.max(leftEdgeX, Math.round(stick.getX()) + stick.getLayoutParams().width + dp(14));
        }
        if (cjSprintBtn != null) {
            int w = cjSprintBtn.getLayoutParams().width;
            int h = cjSprintBtn.getLayoutParams().height;
            cjSprintBtn.setX(clamp(leftEdgeX, 0, Math.max(0, rootW - w)));
            cjSprintBtn.setY(clamp(rootH - dp(88 * sizeScale) - h, 0, Math.max(0, rootH - h)));
        }
        if (cjRollBtn != null) {
            int w = cjRollBtn.getLayoutParams().width;
            int h = cjRollBtn.getLayoutParams().height;
            cjRollBtn.setX(clamp(leftEdgeX, 0, Math.max(0, rootW - w)));
            cjRollBtn.setY(clamp(rootH - dp(36 * sizeScale) - h, 0, Math.max(0, rootH - h)));
        }
        if (cjJumpBtn != null) {
            int w = cjJumpBtn.getLayoutParams().width;
            int h = cjJumpBtn.getLayoutParams().height;
            cjJumpBtn.setX(clamp(rootW - dp(148 * sizeScale) - w, 0, Math.max(0, rootW - w)));
            cjJumpBtn.setY(clamp(rootH - dp(178 * sizeScale) - h, 0, Math.max(0, rootH - h)));
        }
        if (cjFireBtn != null) {
            int w = cjFireBtn.getLayoutParams().width;
            int h = cjFireBtn.getLayoutParams().height;
            cjFireBtn.setX(clamp(rootW - dp(216 * sizeScale) - w, 0, Math.max(0, rootW - w)));
            cjFireBtn.setY(clamp(rootH - dp(170 * sizeScale) - h, 0, Math.max(0, rootH - h)));
        }
        if (cjAimBtn != null) {
            int w = cjAimBtn.getLayoutParams().width;
            int h = cjAimBtn.getLayoutParams().height;
            cjAimBtn.setX(clamp(rootW - dp(292 * sizeScale) - w, 0, Math.max(0, rootW - w)));
            cjAimBtn.setY(clamp(rootH - dp(174 * sizeScale) - h, 0, Math.max(0, rootH - h)));
        }
        if (cjReloadBtn != null) {
            int w = cjReloadBtn.getLayoutParams().width;
            int h = cjReloadBtn.getLayoutParams().height;
            cjReloadBtn.setX(clamp(rootW - dp(294 * sizeScale) - w, 0, Math.max(0, rootW - w)));
            cjReloadBtn.setY(clamp(rootH - dp(132 * sizeScale) - h, 0, Math.max(0, rootH - h)));
        }
        if (cjTargetBtn != null) {
            int w = cjTargetBtn.getLayoutParams().width;
            int h = cjTargetBtn.getLayoutParams().height;
            cjTargetBtn.setX(clamp(rootW - dp(294 * sizeScale) - w, 0, Math.max(0, rootW - w)));
            cjTargetBtn.setY(clamp(rootH - dp(236 * sizeScale) - h, 0, Math.max(0, rootH - h)));
        }
    }

    public void setCjActionListener(CjActionListener listener) {
        this.cjActionListener = listener;
    }

    public void setCjHudVisible(boolean visible) {
        this.cjHudVisible = visible;
        if (!visible) {
            cjWeaponStripOpen = false;
            if (cjFireDown) {
                cjFireDown = false;
                if (cjFireBtn != null)
                    cjFireBtn.setPressedVisual(false);
                if (cjActionListener != null)
                    cjActionListener.onCjFire(false);
            }
            if (cjSprintDown) {
                cjSprintDown = false;
                if (cjSprintBtn != null)
                    cjSprintBtn.setPressed(false);
            }
            if (cjAimActive) {
                cjAimActive = false;
                styleCjAimButton();
                if (cjActionListener != null)
                    cjActionListener.onCjAim(false);
            }
            if (cjAimReticleView != null)
                cjAimReticleView.hideReticle();
            if (cjBannerView != null)
                cjBannerView.setVisibility(GONE);
        } else {
            cjLastAmmo = -1;
            cjLastClip = -1;
            cjLastTotal = -1;
            cjLastStars = -1;
            cjLastCash = -1;
            cjLastBanner = -1;
        }
        if (cjHudContainer != null)
            cjHudContainer.setVisibility(visible ? VISIBLE : GONE);
        if (cjWeaponStrip != null)
            cjWeaponStrip.setVisibility(visible && cjWeaponStripOpen ? VISIBLE : GONE);
        positionTopPills(getWidth());
        updateCjControlVisibility();
    }

    private void updateCjControlVisibility() {
        int touchVis = (cjHudVisible && !gamepadHidden) ? VISIBLE : GONE;
        boolean hasGun = (cjWeaponId >= 2);
        if (cjFireBtn != null)
            cjFireBtn.setVisibility(touchVis);
        if (cjJumpBtn != null)
            cjJumpBtn.setVisibility(touchVis);
        if (cjSprintBtn != null)
            cjSprintBtn.setVisibility(touchVis);
        if (cjRollBtn != null)
            cjRollBtn.setVisibility(touchVis);
        if (cjAimBtn != null)
            cjAimBtn.setVisibility((touchVis == VISIBLE && hasGun) ? VISIBLE : GONE);
        if (cjReloadBtn != null)
            cjReloadBtn.setVisibility((touchVis == VISIBLE && hasGun) ? VISIBLE : GONE);
        if (cjTargetBtn != null)
            cjTargetBtn.setVisibility((touchVis == VISIBLE && hasGun && cjAimActive) ? VISIBLE : GONE);
    }

    public void updateCjAimState(int[] aimState) {
        if (!cjHudVisible || cjAimReticleView == null)
            return;
        if (aimState == null || aimState.length < 5) {
            cjAimReticleView.hideReticle();
            return;
        }
        boolean aiming = (aimState[0] != 0);
        boolean hasLock = (aimState[1] != 0);
        int hpPct = Math.max(0, Math.min(100, aimState[2]));
        float nx = aimState[3] / 1000f;
        float ny = aimState[4] / 1000f;
        if (aiming != cjAimActive) {
            cjAimActive = aiming;
            styleCjAimButton();
            updateCjControlVisibility();
        }
        if (aiming) {
            cjAimReticleView.updateReticle(hasLock, hpPct, nx, ny);
        } else {
            cjAimReticleView.hideReticle();
        }
    }

    private void toggleCjWeaponStrip(boolean open) {
        cjWeaponStripOpen = open && cjHudVisible;
        if (cjWeaponStrip != null)
            cjWeaponStrip.setVisibility(cjWeaponStripOpen ? VISIBLE : GONE);
    }

    private void refreshCjStripHighlight() {
        for (int i = 0; i < cjStripSlots.length; i++) {
            LinearLayout cell = cjStripSlots[i];
            if (cell == null)
                continue;
            boolean active = (i == cjWeaponId);
            GradientDrawable bg = new GradientDrawable();
            bg.setCornerRadius(dp(8));
            if (active) {
                bg.setColor(Color.argb(210, 44, 152, 62));
                bg.setStroke(dp(1.5f), Color.WHITE);
            } else {
                bg.setColor(Color.argb(120, 26, 30, 28));
                bg.setStroke(dp(1), Color.argb(90, 255, 255, 255));
            }
            cell.setBackground(bg);
        }
    }

    public void updateCjHudState(int[] state) {
        if (!cjHudVisible || cjHudContainer == null || state == null || state.length < 9)
            return;
        int weaponId = Math.max(0, Math.min(6, state[0]));
        int ammoInClip = Math.max(0, state[1]);
        int clipSize = Math.max(0, state[2]);
        int totalAmmo = Math.max(0, state[3]);
        int wantedStars = Math.max(0, Math.min(6, state[6]));
        int cash = Math.max(0, state[7]);
        int bannerId = state[8];

        boolean weaponChanged = (weaponId != cjWeaponId);
        if (weaponChanged) {
            cjWeaponId = weaponId;
            if (weaponId < 2 && cjAimActive) {
                cjAimActive = false;
                styleCjAimButton();
                if (cjAimReticleView != null)
                    cjAimReticleView.hideReticle();
            }
            if (cjWeaponBox != null)
                cjWeaponBox.setWeaponId(weaponId);
            if (cjFireBtn != null)
                cjFireBtn.setWeaponId(weaponId);
            refreshCjStripHighlight();
            updateCjControlVisibility();
        }

        if (weaponChanged || ammoInClip != cjLastAmmo || clipSize != cjLastClip || totalAmmo != cjLastTotal) {
            cjLastAmmo = ammoInClip;
            cjLastClip = clipSize;
            cjLastTotal = totalAmmo;
            String wName = CJ_WEAPON_NAMES[weaponId];
            if (weaponId <= 1 || clipSize == 0) {
                cjAmmoText.setText(wName);
                cjAmmoText.setTextColor(Color.WHITE);
            } else {
                cjAmmoText.setText(String.format(java.util.Locale.US, "%s  %d-%d", wName, ammoInClip, totalAmmo));
                cjAmmoText.setTextColor(ammoInClip == 0 ? Color.rgb(255, 110, 90) : Color.WHITE);
            }
        }

        if (wantedStars != cjLastStars) {
            cjLastStars = wantedStars;
            if (cjStarsView != null)
                cjStarsView.setStars(wantedStars);
        }

        if (cash != cjLastCash) {
            cjLastCash = cash;
            if (cjCashText != null)
                cjCashText.setText(String.format(java.util.Locale.US, "$%08d", Math.min(99999999, cash)));
        }

        if (bannerId != cjLastBanner) {
            cjLastBanner = bannerId;
            if (cjBannerView != null) {
                if (bannerId <= 0) {
                    cjBannerView.setVisibility(GONE);
                } else {
                    String text;
                    int col;
                    switch (bannerId) {
                        case 1:
                            text = "GROVE STREET!";
                            col = CJ_GROVE_BRIGHT;
                            break;
                        case 2:
                            text = "HESOYAM!";
                            col = Color.rgb(120, 255, 136);
                            break;
                        case 3:
                            text = "RELOADING...";
                            col = Color.rgb(255, 204, 68);
                            break;
                        case 4:
                            text = "RESPECT +";
                            col = Color.rgb(255, 232, 128);
                            break;
                        case 5:
                            text = "WASTED";
                            col = Color.rgb(235, 62, 62);
                            break;
                        default:
                            text = "";
                            col = Color.WHITE;
                            break;
                    }
                    if (text.isEmpty()) {
                        cjBannerView.setVisibility(GONE);
                    } else {
                        cjBannerView.setText(text);
                        cjBannerView.setTextColor(col);
                        GradientDrawable bbg = new GradientDrawable();
                        bbg.setColor(Color.argb(205, 8, 10, 10));
                        bbg.setCornerRadius(dp(10));
                        bbg.setStroke(dp(1.5f), col);
                        cjBannerView.setBackground(bbg);
                        cjBannerView.setVisibility(VISIBLE);
                    }
                }
            }
        }
    }

    public void setMenuAction(Runnable action) {
        this.menuAction = action;
    }

    public void setTouchWakeAction(Runnable action) {
        this.touchWakeAction = action;
    }

    public void setMouseEventHandler(MouseEventHandler handler) {
        this.mouseEventHandler = handler;
    }

    public static boolean isMouseEvent(MotionEvent ev) {
        if (ev == null)
            return false;
        int src = ev.getSource();
        if ((src & InputDevice.SOURCE_MOUSE) == InputDevice.SOURCE_MOUSE
                || (src & InputDevice.SOURCE_MOUSE_RELATIVE) == InputDevice.SOURCE_MOUSE_RELATIVE) {
            return true;
        }
        return ev.getPointerCount() > 0 && ev.getToolType(0) == MotionEvent.TOOL_TYPE_MOUSE;
    }

    private boolean isInsideVisibleView(View v, MotionEvent ev) {
        if (v == null || v.getVisibility() != VISIBLE)
            return false;
        float x = ev.getX();
        float y = ev.getY();
        return x >= v.getX() && x <= v.getX() + v.getWidth()
                && y >= v.getY() && y <= v.getY() + v.getHeight();
    }

    public void setAutoDashEnabled(boolean enabled) {
        this.autoDashEnabled = enabled;
        if (!enabled) {
            ++dashGeneration;
            dashState = 0;
        }
    }

    public void setSwipeDodgeEnabled(boolean enabled) {
        this.swipeDodgeEnabled = enabled;
    }

    public void setFpsVisible(boolean visible) {
        if (fpsLabel != null)
            fpsLabel.setVisibility(visible ? VISIBLE : GONE);
    }

    public void enterEditMode() {
        setGamepadHidden(false);
        setEditing(true);
    }

    public void setPromptActive(boolean active) {
        if (this.promptActive == active)
            return;
        this.promptActive = active;
        if (useButton == null || editing)
            return;
        if (active) {
            useButton.setBackground(buttonBackground(true, false, true));
            useButton.setTextColor(ACCENT_TEXT);
            useButton.animate().scaleX(1.14f).scaleY(1.14f).setDuration(90).start();
        } else {
            useButton.setBackground(buttonBackground(true, false, false));
            useButton.setTextColor(Color.WHITE);
            useButton.animate().scaleX(1.0f).scaleY(1.0f).setDuration(120).start();
        }
    }

    public void setGamepadHidden(boolean hidden) {
        if (this.gamepadHidden == hidden)
            return;
        this.gamepadHidden = hidden;
        if (hidden && editing)
            setEditing(false);
        int vis = hidden ? INVISIBLE : VISIBLE;
        for (View v : controls.values())
            v.setVisibility(vis);
        editPill.setVisibility(vis);
        if (menuPill != null)
            menuPill.setVisibility(vis);
        if (hidden)
            resetPill.setVisibility(GONE);
        if (hidden && radialMenu != null)
            radialMenu.hideMenu();
        updateCjControlVisibility();
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent ev) {
        if (!editing && mouseEventHandler != null && isMouseEvent(ev)) {
            int act = ev.getActionMasked();
            if (act == MotionEvent.ACTION_DOWN) {
                mouseOnUiPill = !gamepadHidden
                        && (ev.getButtonState() == 0 || (ev.getButtonState() & MotionEvent.BUTTON_PRIMARY) != 0)
                        && (isInsideVisibleView(menuPill, ev)
                            || isInsideVisibleView(editPill, ev)
                            || isInsideVisibleView(summonDock, ev)
                            || isInsideVisibleView(cjHudContainer, ev)
                            || isInsideVisibleView(cjWeaponStrip, ev));
            }
            if (mouseOnUiPill) {
                boolean handled = super.dispatchTouchEvent(ev);
                if (act == MotionEvent.ACTION_UP || act == MotionEvent.ACTION_CANCEL)
                    mouseOnUiPill = false;
                return handled;
            }
            if (mouseEventHandler.onOverlayMouseEvent(ev))
                return true;
        }
        return super.dispatchTouchEvent(ev);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent ev) {
        if (!editing && mouseEventHandler != null && isMouseEvent(ev)) {
            if (mouseOnUiPill)
                return super.dispatchGenericMotionEvent(ev);
            if (mouseEventHandler.onOverlayMouseEvent(ev))
                return true;
        }
        return super.dispatchGenericMotionEvent(ev);
    }

    @Override
    public boolean onInterceptTouchEvent(MotionEvent ev) {
        if (gamepadHidden && !isMouseEvent(ev) && ev.getActionMasked() == MotionEvent.ACTION_DOWN) {
            setGamepadHidden(false);
            if (touchWakeAction != null)
                touchWakeAction.run();
        }
        return super.onInterceptTouchEvent(ev);
    }

    private static int clamp(int value, int min, int max) {
        return Math.max(min, Math.min(max, value));
    }

    private static String layoutKeyX(String id) {
        return "lay_" + id + "_x";
    }

    private static String layoutKeyY(String id) {
        return "lay_" + id + "_y";
    }

    private void resetLayout() {
        SharedPreferences.Editor editor = prefs.edit();
        for (String id : controls.keySet()) {
            editor.remove(layoutKeyX(id));
            editor.remove(layoutKeyY(id));
        }
        editor.apply();
        applyPositions();
        BootLog.append(getContext(), "overlay layout reset to defaults (0.43-m42-playerperf), style "
                + controlStyle);
    }

    public String describeLayout() {
        StringBuilder out = new StringBuilder();
        out.append("style=").append(controlStyle);
        out.append(" root=").append(getWidth()).append('x').append(getHeight());
        for (Map.Entry<String, View> entry : controls.entrySet()) {
            View view = entry.getValue();
            out.append(' ').append(entry.getKey()).append("=[")
                    .append(Math.round(view.getX())).append(',').append(Math.round(view.getY()))
                    .append(' ').append(view.getWidth()).append('x').append(view.getHeight()).append(']');
        }
        out.append(" fps=").append(fpsLabel.getVisibility() == VISIBLE ? "shown" : "hidden");
        return out.toString();
    }

    // ---- edit mode ---------------------------------------------------------

    public boolean isEditing() {
        return editing;
    }

    public void leaveEditMode() {
        if (editing)
            setEditing(false);
    }

    private void setEditing(boolean on) {
        editing = on;
        TouchPad.setEditing(on);
        editPill.setText(on ? "DONE" : "EDIT");
        resetPill.setVisibility(on ? VISIBLE : GONE);
        if (on && radialMenu != null)
            radialMenu.hideMenu();
        for (Map.Entry<String, View> entry : controls.entrySet()) {
            View view = entry.getValue();
            if (view instanceof EditableVisual)
                ((EditableVisual) view).setEditingVisual(on);
            if (view instanceof Button) {
                Button b = (Button) view;
                if (on) {
                    releaseButton(b);
                    b.setOnTouchListener(dragListener);
                } else if (padButtons.containsKey(b)) {
                    b.setOnTouchListener(gameTouchListener);
                } else {
                    b.setOnTouchListener(actionTouchListener);
                }
                PadBtn pad = padButtons.get(b);
                if (pad != null)
                    b.setBackground(buttonBackground(pad.round, on, false));
            } else {
                // Sticks and the custom scheme views (evade zone, radar
                // target, radial hub) handle touches themselves in game
                // mode; in edit mode the drag listener takes over.
                view.setOnTouchListener(on ? dragListener : null);
            }
        }
        BootLog.append(getContext(), "overlay edit mode " + (on ? "ON - drag the controls, DONE to finish"
                : "off - layout saved") + " (style " + controlStyle + ")");
    }

    private final OnTouchListener dragListener = new OnTouchListener() {
        private float startViewX;
        private float startViewY;
        private float startRawX;
        private float startRawY;
        private String draggedId;

        @Override
        public boolean onTouch(View view, MotionEvent event) {
            switch (event.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    draggedId = idOf(view);
                    startViewX = view.getX();
                    startViewY = view.getY();
                    startRawX = event.getRawX();
                    startRawY = event.getRawY();
                    view.bringToFront();
                    editPill.bringToFront();
                    resetPill.bringToFront();
                    if (radialMenu != null)
                        radialMenu.bringToFront();
                    return true;
                case MotionEvent.ACTION_MOVE: {
                    int maxX = Math.max(0, getWidth() - view.getWidth());
                    int maxY = Math.max(0, getHeight() - view.getHeight());
                    view.setX(clamp(Math.round(startViewX + event.getRawX() - startRawX), 0, maxX));
                    view.setY(clamp(Math.round(startViewY + event.getRawY() - startRawY), 0, maxY));
                    return true;
                }
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    if (draggedId != null) {
                        prefs.edit()
                                .putInt(layoutKeyX(draggedId), Math.round(view.getX()))
                                .putInt(layoutKeyY(draggedId), Math.round(view.getY()))
                                .apply();
                        draggedId = null;
                    }
                    return true;
                default:
                    return false;
            }
        }
    };

    private String idOf(View view) {
        for (Map.Entry<String, View> entry : controls.entrySet())
            if (entry.getValue() == view)
                return entry.getKey();
        return null;
    }

    // ---- FPS label -----------------------------------------------------------

    public void setFpsText(String text) {
        if (text != null && !text.isEmpty())
            fpsLabel.setText(text);
    }

    // ---- the move stick (custom view; a stick cannot be a Button) -----------

    interface StickListener {
        void onStick(float x, float y);
    }

    // A virtual analog stick: a base ring and a knob that follows the
    // finger, clamped to the ring. Reports -1..1, down/right positive.
    // Colours match the native buttons: dark fill, light rim (amber in
    // edit mode), accent-orange knob centre. m40 adds an optional tap
    // action (scheme C's knob-tap 180 turn): a short touch that barely
    // moves the knob fires it on release.
    static final class StickView extends View implements EditableVisual {
        private final StickListener listener;
        private final float opacityFactor;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint knobPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private int pointerId = -1;
        private float knobX;
        private float knobY;
        private boolean editingVisual;
        private Runnable tapAction;
        private long downTimeMs;
        private float maxDeflection;

        StickView(Context context, float opacityFactor, StickListener listener) {
            super(context);
            this.listener = listener;
            this.opacityFactor = opacityFactor;
            setClickable(true);
        }

        @Override
        public void setEditingVisual(boolean on) {
            editingVisual = on;
            invalidate();
        }

        void setTapAction(Runnable action) {
            tapAction = action;
        }

        private int alpha(int base) {
            return Math.round(base * opacityFactor);
        }

        @Override
        public boolean onTouchEvent(MotionEvent event) {
            switch (event.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    pointerId = event.getPointerId(0);
                    downTimeMs = event.getEventTime();
                    maxDeflection = 0f;
                    update(event, 0);
                    return true;
                case MotionEvent.ACTION_POINTER_DOWN: {
                    if (pointerId == -1) {
                        int index = event.getActionIndex();
                        pointerId = event.getPointerId(index);
                        downTimeMs = event.getEventTime();
                        maxDeflection = 0f;
                        update(event, index);
                    }
                    return true;
                }
                case MotionEvent.ACTION_MOVE: {
                    int index = pointerId == -1 ? -1 : event.findPointerIndex(pointerId);
                    if (index >= 0)
                        update(event, index);
                    return true;
                }
                case MotionEvent.ACTION_POINTER_UP:
                    if (event.getPointerId(event.getActionIndex()) == pointerId)
                        release();
                    return true;
                case MotionEvent.ACTION_UP:
                    if (pointerId != -1) {
                        if (tapAction != null
                                && event.getEventTime() - downTimeMs < 260
                                && maxDeflection < 0.25f)
                            tapAction.run();
                        release();
                    }
                    return true;
                case MotionEvent.ACTION_CANCEL:
                    if (pointerId != -1)
                        release();
                    return true;
                default:
                    return super.onTouchEvent(event);
            }
        }

        private void update(MotionEvent event, int index) {
            float range = Math.min(getWidth(), getHeight()) / 2f;
            if (range <= 0f)
                return;
            float dx = (event.getX(index) - getWidth() / 2f) / range;
            float dy = (event.getY(index) - getHeight() / 2f) / range;
            float length = (float) Math.hypot(dx, dy);
            if (length > 1f) {
                dx /= length;
                dy /= length;
                length = 1f;
            }
            if (length > maxDeflection)
                maxDeflection = length;
            knobX = dx;
            knobY = dy;
            if (length < 0.08f) {
                dx = 0f;
                dy = 0f;
            }
            listener.onStick(dx, dy);
            invalidate();
        }

        private void release() {
            pointerId = -1;
            knobX = 0f;
            knobY = 0f;
            listener.onStick(0f, 0f);
            invalidate();
        }

        @Override
        protected void onDraw(Canvas canvas) {
            float cx = getWidth() / 2f;
            float cy = getHeight() / 2f;
            float radius = Math.min(getWidth(), getHeight()) / 2f - 4f;
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(Color.argb(alpha(115), 13, 14, 20));
            canvas.drawCircle(cx, cy, radius, paint);
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(3f);
            paint.setColor(editingVisual ? Color.argb(255, 255, 210, 60)
                    : Color.argb(alpha(205), 255, 255, 255));
            canvas.drawCircle(cx, cy, radius, paint);
            float knobRadius = radius * 0.42f;
            float travel = radius - knobRadius;
            float kx = cx + knobX * travel;
            float ky = cy + knobY * travel;
            knobPaint.setStyle(Paint.Style.FILL);
            knobPaint.setColor(Color.argb(alpha(190), 235, 235, 240));
            canvas.drawCircle(kx, ky, knobRadius, knobPaint);
            knobPaint.setColor(Color.argb(alpha(235), Color.red(ACCENT), Color.green(ACCENT), Color.blue(ACCENT)));
            canvas.drawCircle(kx, ky, knobRadius * 0.34f, knobPaint);
        }
    }

    // ---- scheme B: the evade zone -------------------------------------------

    interface FlickListener {
        void onFlick(float x, float y);
    }

    // The right-side flick area of scheme B. A dodge fires only from a
    // real flick: at least 56 dp of travel, done within 450 ms, at an
    // average speed of at least 0.30 dp/ms - a tap, a slow drag, or a
    // finger resting on the zone never dodges. Buttons sit on top of
    // the zone and consume their own touches, so attack taps can never
    // start a flick. Direction is the gesture's dominant axis: up =
    // duck (0,-1), down = backflip (0,1), left/right = side dodges.
    // The zone paints only a faint hint (the mockup's ghost pad); the
    // design's fade-after-learning needs game state the shell cannot
    // see, so the hint simply stays very faint.
    static final class EvadeZoneView extends View implements EditableVisual {
        private static final float MIN_DISTANCE_DP = 56f;
        private static final long MAX_DURATION_MS = 450;
        private static final float MIN_SPEED_DP_PER_MS = 0.30f;

        private final FlickListener listener;
        private final float density;
        private final float opacityFactor;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private boolean editingVisual;
        private int pointerId = -1;
        private float startX;
        private float startY;
        private long startMs;
        private boolean fired;

        EvadeZoneView(Context context, float density, float opacityFactor, FlickListener listener) {
            super(context);
            this.listener = listener;
            this.density = density;
            this.opacityFactor = opacityFactor;
            setClickable(true);
        }

        @Override
        public void setEditingVisual(boolean on) {
            editingVisual = on;
            invalidate();
        }

        private int alpha(int base) {
            return Math.round(base * opacityFactor);
        }

        private float dp(float value) {
            return value * density;
        }

        @Override
        public boolean onTouchEvent(MotionEvent event) {
            switch (event.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    if (pointerId == -1) {
                        pointerId = event.getPointerId(0);
                        startX = event.getX(0);
                        startY = event.getY(0);
                        startMs = event.getEventTime();
                        fired = false;
                    }
                    return true;
                case MotionEvent.ACTION_MOVE: {
                    int index = pointerId == -1 ? -1 : event.findPointerIndex(pointerId);
                    if (index >= 0)
                        maybeFire(event, index);
                    return true;
                }
                case MotionEvent.ACTION_POINTER_UP:
                    if (event.getPointerId(event.getActionIndex()) == pointerId) {
                        maybeFire(event, event.getActionIndex());
                        pointerId = -1;
                    }
                    return true;
                case MotionEvent.ACTION_UP:
                    if (pointerId != -1) {
                        int index = event.findPointerIndex(pointerId);
                        if (index >= 0)
                            maybeFire(event, index);
                        pointerId = -1;
                    }
                    return true;
                case MotionEvent.ACTION_CANCEL:
                    pointerId = -1;
                    return true;
                default:
                    return super.onTouchEvent(event);
            }
        }

        private void maybeFire(MotionEvent event, int index) {
            if (fired || pointerId == -1)
                return;
            float dx = event.getX(index) - startX;
            float dy = event.getY(index) - startY;
            float distance = (float) Math.hypot(dx, dy);
            long elapsed = Math.max(1, event.getEventTime() - startMs);
            if (distance < dp(MIN_DISTANCE_DP))
                return;
            if (elapsed > MAX_DURATION_MS)
                return;
            if (distance / elapsed < dp(MIN_SPEED_DP_PER_MS))
                return;
            fired = true;
            performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
            if (Math.abs(dx) >= Math.abs(dy))
                listener.onFlick(Math.signum(dx), 0f);
            else
                listener.onFlick(0f, Math.signum(dy));
        }

        @Override
        protected void onDraw(Canvas canvas) {
            float inset = dp(6);
            RectF bounds = new RectF(inset, inset, getWidth() - inset, getHeight() - inset);
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(Color.argb(alpha(editingVisual ? 60 : 26), 255, 255, 255));
            canvas.drawRoundRect(bounds, dp(18), dp(18), paint);
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(dp(2));
            if (editingVisual) {
                paint.setColor(Color.argb(255, 255, 210, 60));
            } else {
                paint.setColor(Color.argb(alpha(90), 255, 255, 255));
                paint.setPathEffect(new android.graphics.DashPathEffect(
                        new float[]{dp(10), dp(8)}, 0));
            }
            canvas.drawRoundRect(bounds, dp(18), dp(18), paint);
            paint.setPathEffect(null);

            // The ghost hint: dashed circle with four direction arrows,
            // echoing the PS2 right stick this zone replaces.
            float cx = getWidth() / 2f;
            float cy = getHeight() * 0.30f;
            float radius = dp(52);
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(dp(2));
            paint.setColor(Color.argb(alpha(editingVisual ? 200 : 80), 255, 255, 255));
            paint.setPathEffect(new android.graphics.DashPathEffect(
                    new float[]{dp(7), dp(6)}, 0));
            canvas.drawCircle(cx, cy, radius, paint);
            paint.setPathEffect(null);
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(Color.argb(alpha(editingVisual ? 230 : 110),
                    Color.red(ACCENT), Color.green(ACCENT), Color.blue(ACCENT)));
            drawArrow(canvas, cx, cy - radius * 0.55f, 0); // up
            drawArrow(canvas, cx, cy + radius * 0.55f, 1); // down
            drawArrow(canvas, cx - radius * 0.55f, cy, 2); // left
            drawArrow(canvas, cx + radius * 0.55f, cy, 3); // right
            canvas.drawCircle(cx, cy, dp(7), paint);

            textPaint.setColor(Color.argb(alpha(editingVisual ? 255 : 120), 255, 255, 255));
            textPaint.setTextSize(dp(12));
            textPaint.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
            textPaint.setTextAlign(Paint.Align.CENTER);
            canvas.drawText(editingVisual ? "EVADE ZONE - drag to move" : "FLICK TO DODGE",
                    cx, dp(30), textPaint);
        }

        // A small filled triangle pointing up(0)/down(1)/left(2)/right(3).
        private void drawArrow(Canvas canvas, float cx, float cy, int direction) {
            float s = dp(9);
            Path path = new Path();
            switch (direction) {
                case 0:
                    path.moveTo(cx, cy - s);
                    path.lineTo(cx - s * 0.8f, cy + s * 0.6f);
                    path.lineTo(cx + s * 0.8f, cy + s * 0.6f);
                    break;
                case 1:
                    path.moveTo(cx, cy + s);
                    path.lineTo(cx - s * 0.8f, cy - s * 0.6f);
                    path.lineTo(cx + s * 0.8f, cy - s * 0.6f);
                    break;
                case 2:
                    path.moveTo(cx - s, cy);
                    path.lineTo(cx + s * 0.6f, cy - s * 0.8f);
                    path.lineTo(cx + s * 0.6f, cy + s * 0.8f);
                    break;
                default:
                    path.moveTo(cx + s, cy);
                    path.lineTo(cx - s * 0.6f, cy - s * 0.8f);
                    path.lineTo(cx - s * 0.6f, cy + s * 0.8f);
                    break;
            }
            path.close();
            canvas.drawPath(path, paint);
        }
    }

    // ---- scheme B: the radar tap target --------------------------------------

    // A transparent tap target over the top-right corner, where the
    // game draws its radar: tapping it opens the map (a SELECT pulse).
    // Invisible in game (the game's own radar art is the affordance);
    // it outlines itself in edit mode so it can be found and dragged.
    static final class RadarTapView extends View implements EditableVisual {
        private final Runnable tapAction;
        private final float density;
        private final float opacityFactor;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private boolean editingVisual;
        private long downMs;
        private float downX;
        private float downY;

        RadarTapView(Context context, float density, float opacityFactor, Runnable tapAction) {
            super(context);
            this.tapAction = tapAction;
            this.density = density;
            this.opacityFactor = opacityFactor;
            setClickable(true);
        }

        @Override
        public void setEditingVisual(boolean on) {
            editingVisual = on;
            invalidate();
        }

        private float dp(float value) {
            return value * density;
        }

        @Override
        public boolean onTouchEvent(MotionEvent event) {
            switch (event.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    downMs = event.getEventTime();
                    downX = event.getX();
                    downY = event.getY();
                    return true;
                case MotionEvent.ACTION_UP:
                    if (event.getEventTime() - downMs < 300
                            && Math.hypot(event.getX() - downX, event.getY() - downY) < dp(24)) {
                        performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
                        tapAction.run();
                    }
                    return true;
                default:
                    return true;
            }
        }

        @Override
        protected void onDraw(Canvas canvas) {
            if (!editingVisual)
                return;
            float inset = dp(4);
            RectF bounds = new RectF(inset, inset, getWidth() - inset, getHeight() - inset);
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(dp(2));
            paint.setColor(Color.argb(255, 255, 210, 60));
            paint.setPathEffect(new android.graphics.DashPathEffect(
                    new float[]{dp(8), dp(6)}, 0));
            canvas.drawRoundRect(bounds, dp(12), dp(12), paint);
            paint.setPathEffect(null);
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(Color.WHITE);
            paint.setTextSize(dp(11));
            paint.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
            paint.setTextAlign(Paint.Align.CENTER);
            canvas.drawText("MAP (radar tap)", getWidth() / 2f, getHeight() / 2f, paint);
        }
    }

    // ---- scheme C: the SPECIAL hub and its radial menu ------------------------

    // The hub itself: a round hold-target. It tracks its own pointer,
    // reports the swipe direction (from the hub's centre, past a 40 dp
    // dead radius) as a wedge, and fires on release. The drawing of the
    // menu belongs to RadialMenuView; the hub only draws its face.
    static final class SpecialHubView extends View implements EditableVisual {
        interface HubListener {
            void onHubDown(float centreX, float centreY);

            void onHubDirection(int wedge);

            void onHubRelease(int wedge);
        }

        private final HubListener listener;
        private final float density;
        private final float opacityFactor;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private boolean editingVisual;
        private int pointerId = -1;
        private float centreX;
        private float centreY;
        private int wedge = WEDGE_NONE;

        SpecialHubView(Context context, float density, float opacityFactor, HubListener listener) {
            super(context);
            this.listener = listener;
            this.density = density;
            this.opacityFactor = opacityFactor;
            setClickable(true);
        }

        @Override
        public void setEditingVisual(boolean on) {
            editingVisual = on;
            invalidate();
        }

        private int alpha(int base) {
            return Math.round(base * opacityFactor);
        }

        private float dp(float value) {
            return value * density;
        }

        @Override
        public boolean onTouchEvent(MotionEvent event) {
            switch (event.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    if (pointerId == -1) {
                        pointerId = event.getPointerId(0);
                        centreX = getX() + getWidth() / 2f;
                        centreY = getY() + getHeight() / 2f;
                        wedge = WEDGE_NONE;
                        performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
                        listener.onHubDown(centreX, centreY);
                        track(event, 0);
                    }
                    return true;
                case MotionEvent.ACTION_MOVE: {
                    int index = pointerId == -1 ? -1 : event.findPointerIndex(pointerId);
                    if (index >= 0)
                        track(event, index);
                    return true;
                }
                case MotionEvent.ACTION_POINTER_UP:
                    if (event.getPointerId(event.getActionIndex()) == pointerId) {
                        pointerId = -1;
                        listener.onHubRelease(wedge);
                        wedge = WEDGE_NONE;
                    }
                    return true;
                case MotionEvent.ACTION_UP:
                    if (pointerId != -1) {
                        pointerId = -1;
                        listener.onHubRelease(wedge);
                        wedge = WEDGE_NONE;
                    }
                    return true;
                case MotionEvent.ACTION_CANCEL:
                    if (pointerId != -1) {
                        pointerId = -1;
                        wedge = WEDGE_NONE;
                        listener.onHubRelease(WEDGE_NONE);
                    }
                    return true;
                default:
                    return super.onTouchEvent(event);
            }
        }

        private void track(MotionEvent event, int index) {
            float fx = getX() + event.getX(index);
            float fy = getY() + event.getY(index);
            float dx = fx - centreX;
            float dy = fy - centreY;
            int next = WEDGE_NONE;
            if (Math.hypot(dx, dy) > dp(40)) {
                double angle = Math.toDegrees(Math.atan2(dy, dx));
                if (angle >= -45 && angle < 45)
                    next = WEDGE_RIGHT;
                else if (angle >= 45 && angle < 135)
                    next = WEDGE_DOWN;
                else if (angle >= -135 && angle < -45)
                    next = WEDGE_UP;
                else
                    next = WEDGE_LEFT;
            }
            if (next != wedge) {
                wedge = next;
                if (wedge != WEDGE_NONE)
                    performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP);
                listener.onHubDirection(wedge);
            }
        }

        @Override
        protected void onDraw(Canvas canvas) {
            float cx = getWidth() / 2f;
            float cy = getHeight() / 2f;
            float radius = Math.min(getWidth(), getHeight()) / 2f - dp(3);
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(Color.argb(alpha(150), 13, 14, 20));
            canvas.drawCircle(cx, cy, radius, paint);
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(dp(3));
            paint.setColor(editingVisual ? Color.argb(255, 255, 210, 60)
                    : Color.argb(alpha(255), Color.red(ACCENT), Color.green(ACCENT), Color.blue(ACCENT)));
            canvas.drawCircle(cx, cy, radius, paint);
            textPaint.setColor(Color.WHITE);
            textPaint.setTextAlign(Paint.Align.CENTER);
            textPaint.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
            textPaint.setTextSize(dp(13));
            canvas.drawText("SPECIAL", cx, cy - dp(2), textPaint);
            textPaint.setTypeface(android.graphics.Typeface.DEFAULT);
            textPaint.setTextSize(dp(9));
            textPaint.setColor(Color.argb(alpha(200), 255, 255, 255));
            canvas.drawText("hold + swipe", cx, cy + dp(13), textPaint);
        }
    }

    // The radial menu drawn while the hub is held. Pure drawing: it is
    // never clickable and holds no listener, so the hub keeps its
    // pointer stream underneath it.
    static final class RadialMenuView extends View {
        private final float density;
        private final float opacityFactor;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private float centreX;
        private float centreY;
        private int selected = WEDGE_NONE;
        private boolean shown;

        RadialMenuView(Context context, float density, float opacityFactor) {
            super(context);
            this.density = density;
            this.opacityFactor = opacityFactor;
        }

        void showAt(float centreX, float centreY) {
            this.centreX = centreX;
            this.centreY = centreY;
            selected = WEDGE_NONE;
            shown = true;
            setVisibility(VISIBLE);
            invalidate();
        }

        void setSelected(int wedge) {
            if (wedge != selected) {
                selected = wedge;
                invalidate();
            }
        }

        void hideMenu() {
            shown = false;
            selected = WEDGE_NONE;
            setVisibility(GONE);
        }

        private int alpha(int base) {
            return Math.round(base * opacityFactor);
        }

        private float dp(float value) {
            return value * density;
        }

        @Override
        protected void onDraw(Canvas canvas) {
            if (!shown)
                return;
            float radius = dp(118);
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(Color.argb(alpha(205), 13, 14, 20));
            canvas.drawCircle(centreX, centreY, radius, paint);

            // The selected wedge's slice.
            if (selected != WEDGE_NONE) {
                float start;
                switch (selected) {
                    case WEDGE_RIGHT:
                        start = -45;
                        break;
                    case WEDGE_DOWN:
                        start = 45;
                        break;
                    case WEDGE_LEFT:
                        start = 135;
                        break;
                    default:
                        start = -135;
                        break;
                }
                paint.setColor(Color.argb(alpha(170), Color.red(ACCENT), Color.green(ACCENT),
                        Color.blue(ACCENT)));
                canvas.drawArc(new RectF(centreX - radius, centreY - radius,
                        centreX + radius, centreY + radius), start, 90, true, paint);
            }

            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(dp(2));
            paint.setColor(Color.argb(alpha(230), 255, 255, 255));
            canvas.drawCircle(centreX, centreY, radius, paint);
            // Divider spokes at the four sector boundaries.
            paint.setStrokeWidth(dp(1.5f));
            for (int i = 0; i < 4; i++) {
                double a = Math.toRadians(45 + i * 90);
                canvas.drawLine(centreX, centreY,
                        centreX + (float) (Math.cos(a) * radius),
                        centreY + (float) (Math.sin(a) * radius), paint);
            }
            // The dead zone the finger must leave before a wedge arms.
            paint.setColor(Color.argb(alpha(120), 255, 255, 255));
            canvas.drawCircle(centreX, centreY, dp(40), paint);

            textPaint.setTextAlign(Paint.Align.CENTER);
            textPaint.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
            textPaint.setTextSize(dp(12));
            float labelR = radius * 0.70f;
            drawLabel(canvas, "ROULETTE", centreX, centreY - labelR, selected == WEDGE_UP);
            drawLabel(canvas, "GOD HAND", centreX + labelR, centreY, selected == WEDGE_RIGHT);
            drawLabel(canvas, "TAUNT", centreX, centreY + labelR, selected == WEDGE_DOWN);
            drawLabel(canvas, "MAP", centreX - labelR, centreY, selected == WEDGE_LEFT);
        }

        private void drawLabel(Canvas canvas, String text, float x, float y, boolean active) {
            textPaint.setColor(active ? Color.WHITE
                    : Color.argb(alpha(190), 255, 255, 255));
            float baseline = y - (textPaint.descent() + textPaint.ascent()) / 2f;
            canvas.drawText(text, x, baseline, textPaint);
        }
    }

    // ---- CJ (GTA San Andreas) Custom Vector HUD Views -----------------------

    private static void drawCjWeaponSilhouette(Canvas canvas, Paint paint, int weaponId,
                                               float cx, float cy, float size) {
        float s = size * 0.42f;
        paint.setStyle(Paint.Style.FILL);
        paint.setStrokeCap(Paint.Cap.ROUND);
        paint.setStrokeJoin(Paint.Join.ROUND);

        switch (weaponId) {
            case 0: { // FIST (GTA SA iconic clenched fist)
                paint.setColor(Color.rgb(245, 210, 168));
                canvas.drawRoundRect(new RectF(cx - s * 0.72f, cy - s * 0.52f, cx + s * 0.72f, cy + s * 0.35f),
                        s * 0.25f, s * 0.25f, paint);
                // Wrist cuff
                canvas.drawRoundRect(new RectF(cx - s * 0.44f, cy + s * 0.25f, cx + s * 0.44f, cy + s * 0.75f),
                        s * 0.14f, s * 0.14f, paint);
                // Knuckle dividers
                paint.setColor(Color.rgb(60, 42, 28));
                paint.setStyle(Paint.Style.STROKE);
                paint.setStrokeWidth(Math.max(1.5f, size * 0.045f));
                for (int k = -1; k <= 1; k++) {
                    float kx = cx + k * s * 0.34f;
                    canvas.drawLine(kx, cy - s * 0.48f, kx, cy + s * 0.04f, paint);
                }
                // Thumb curl
                canvas.drawLine(cx - s * 0.55f, cy + s * 0.14f, cx + s * 0.32f, cy + s * 0.14f, paint);
                break;
            }
            case 1: { // BASEBALL BAT
                canvas.save();
                canvas.rotate(-38f, cx, cy);
                paint.setColor(Color.rgb(218, 168, 102));
                Path bat = new Path();
                bat.moveTo(cx - s * 0.92f, cy - s * 0.12f);
                bat.lineTo(cx + s * 0.88f, cy - s * 0.30f);
                bat.lineTo(cx + s * 0.96f, cy);
                bat.lineTo(cx + s * 0.88f, cy + s * 0.30f);
                bat.lineTo(cx - s * 0.92f, cy + s * 0.12f);
                bat.close();
                canvas.drawPath(bat, paint);
                // Grip tape
                paint.setColor(Color.rgb(42, 42, 46));
                canvas.drawRect(cx - s * 0.94f, cy - s * 0.14f, cx - s * 0.42f, cy + s * 0.14f, paint);
                canvas.restore();
                break;
            }
            case 2: { // DESERT EAGLE
                paint.setColor(Color.rgb(220, 226, 234));
                // Heavy slide
                canvas.drawRoundRect(new RectF(cx - s * 0.82f, cy - s * 0.46f, cx + s * 0.90f, cy - s * 0.02f),
                        s * 0.08f, s * 0.08f, paint);
                // Frame & trigger guard
                paint.setColor(Color.rgb(165, 174, 186));
                canvas.drawRect(cx - s * 0.62f, cy - s * 0.04f, cx + s * 0.55f, cy + s * 0.16f, paint);
                // Grip
                paint.setColor(Color.rgb(58, 62, 70));
                Path grip = new Path();
                grip.moveTo(cx - s * 0.62f, cy + s * 0.08f);
                grip.lineTo(cx - s * 0.18f, cy + s * 0.08f);
                grip.lineTo(cx - s * 0.34f, cy + s * 0.78f);
                grip.lineTo(cx - s * 0.80f, cy + s * 0.72f);
                grip.close();
                canvas.drawPath(grip, paint);
                break;
            }
            case 3: { // PUMP SHOTGUN
                // Wooden stock
                paint.setColor(Color.rgb(168, 102, 52));
                Path stock = new Path();
                stock.moveTo(cx - s * 1.02f, cy + s * 0.06f);
                stock.lineTo(cx - s * 0.45f, cy - s * 0.12f);
                stock.lineTo(cx - s * 0.45f, cy + s * 0.22f);
                stock.lineTo(cx - s * 0.98f, cy + s * 0.42f);
                stock.close();
                canvas.drawPath(stock, paint);
                // Receiver & long barrel
                paint.setColor(Color.rgb(205, 212, 222));
                canvas.drawRect(cx - s * 0.48f, cy - s * 0.20f, cx + s * 1.02f, cy - s * 0.02f, paint);
                canvas.drawRect(cx - s * 0.48f, cy - s * 0.02f, cx + s * 0.72f, cy + s * 0.12f, paint);
                // Forend pump
                paint.setColor(Color.rgb(154, 92, 46));
                canvas.drawRoundRect(new RectF(cx + s * 0.04f, cy - s * 0.02f, cx + s * 0.56f, cy + s * 0.24f),
                        s * 0.07f, s * 0.07f, paint);
                break;
            }
            case 4: { // MICRO-SMG (UZI)
                paint.setColor(Color.rgb(190, 198, 210));
                // Compact receiver
                canvas.drawRoundRect(new RectF(cx - s * 0.65f, cy - s * 0.44f, cx + s * 0.56f, cy + s * 0.06f),
                        s * 0.08f, s * 0.08f, paint);
                // Barrel
                canvas.drawRect(cx + s * 0.52f, cy - s * 0.30f, cx + s * 0.95f, cy - s * 0.12f, paint);
                // Central grip + extended vertical mag
                paint.setColor(Color.rgb(110, 118, 130));
                canvas.drawRect(cx - s * 0.18f, cy + s * 0.04f, cx + s * 0.18f, cy + s * 0.52f, paint);
                paint.setColor(Color.rgb(75, 82, 92));
                canvas.drawRect(cx - s * 0.12f, cy + s * 0.48f, cx + s * 0.12f, cy + s * 0.90f, paint);
                break;
            }
            case 5: { // AK-47
                // Wooden stock
                paint.setColor(Color.rgb(176, 108, 52));
                Path stock = new Path();
                stock.moveTo(cx - s * 1.04f, cy - s * 0.02f);
                stock.lineTo(cx - s * 0.50f, cy - s * 0.18f);
                stock.lineTo(cx - s * 0.50f, cy + s * 0.16f);
                stock.lineTo(cx - s * 1.00f, cy + s * 0.34f);
                stock.close();
                canvas.drawPath(stock, paint);
                // Receiver + barrel + gas tube
                paint.setColor(Color.rgb(198, 204, 214));
                canvas.drawRect(cx - s * 0.52f, cy - s * 0.22f, cx + s * 0.42f, cy + s * 0.12f, paint);
                canvas.drawRect(cx + s * 0.40f, cy - s * 0.18f, cx + s * 1.04f, cy - s * 0.04f, paint);
                // Handguard
                paint.setColor(Color.rgb(176, 108, 52));
                canvas.drawRect(cx + s * 0.24f, cy - s * 0.20f, cx + s * 0.66f, cy + s * 0.08f, paint);
                // Iconic curved banana magazine
                paint.setColor(Color.rgb(142, 86, 44));
                Path mag = new Path();
                mag.moveTo(cx - s * 0.04f, cy + s * 0.10f);
                mag.lineTo(cx + s * 0.24f, cy + s * 0.10f);
                mag.lineTo(cx + s * 0.42f, cy + s * 0.74f);
                mag.lineTo(cx + s * 0.16f, cy + s * 0.80f);
                mag.close();
                canvas.drawPath(mag, paint);
                // Pistol grip
                paint.setColor(Color.rgb(92, 56, 32));
                canvas.drawRect(cx - s * 0.42f, cy + s * 0.12f, cx - s * 0.22f, cy + s * 0.54f, paint);
                break;
            }
            case 6:
            default: { // RPG-7
                // Launch tube
                paint.setColor(Color.rgb(146, 162, 134));
                canvas.drawRect(cx - s * 0.96f, cy - s * 0.16f, cx + s * 0.60f, cy + s * 0.14f, paint);
                // Rear exhaust flare
                paint.setColor(Color.rgb(108, 118, 106));
                Path rear = new Path();
                rear.moveTo(cx - s * 1.06f, cy - s * 0.24f);
                rear.lineTo(cx - s * 0.82f, cy - s * 0.14f);
                rear.lineTo(cx - s * 0.82f, cy + s * 0.12f);
                rear.lineTo(cx - s * 1.06f, cy + s * 0.22f);
                rear.close();
                canvas.drawPath(rear, paint);
                // Bulbous warhead
                paint.setColor(Color.rgb(86, 198, 96));
                Path warhead = new Path();
                warhead.moveTo(cx + s * 0.52f, cy - s * 0.14f);
                warhead.lineTo(cx + s * 0.78f, cy - s * 0.34f);
                warhead.lineTo(cx + s * 1.06f, cy);
                warhead.lineTo(cx + s * 0.78f, cy + s * 0.34f);
                warhead.lineTo(cx + s * 0.52f, cy + s * 0.14f);
                warhead.close();
                canvas.drawPath(warhead, paint);
                // Dual grips
                paint.setColor(Color.rgb(66, 72, 68));
                canvas.drawRect(cx - s * 0.18f, cy + s * 0.14f, cx - s * 0.02f, cy + s * 0.56f, paint);
                canvas.drawRect(cx + s * 0.24f, cy + s * 0.14f, cx + s * 0.40f, cy + s * 0.50f, paint);
                break;
            }
        }
    }

    static final class CjWeaponIconView extends View {
        private static final String[] ICON_RES_NAMES = {
                "cj_wpn_fist", "cj_wpn_bat", "cj_wpn_deagle",
                "cj_wpn_shotgun", "cj_wpn_smg", "cj_wpn_ak47", "cj_wpn_rpg"
        };
        private static Bitmap[] cachedIcons;

        private final float density;
        private final boolean framed;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
        private final RectF dstRect = new RectF();
        private int weaponId = 0;

        private static Bitmap getIconBitmap(Context ctx, int id) {
            if (id < 0 || id >= ICON_RES_NAMES.length)
                return null;
            if (cachedIcons == null) {
                cachedIcons = new Bitmap[ICON_RES_NAMES.length];
                String pkg = ctx.getPackageName();
                for (int i = 0; i < ICON_RES_NAMES.length; i++) {
                    try {
                        int resId = ctx.getResources().getIdentifier(ICON_RES_NAMES[i], "drawable", pkg);
                        if (resId != 0)
                            cachedIcons[i] = BitmapFactory.decodeResource(ctx.getResources(), resId);
                    } catch (Throwable ignored) {
                    }
                }
            }
            return cachedIcons[id];
        }

        CjWeaponIconView(Context context, float density, boolean framed) {
            super(context);
            this.density = density;
            this.framed = framed;
            if (framed)
                setClickable(true);
        }

        void setWeaponId(int id) {
            int clamped = Math.max(0, Math.min(6, id));
            if (clamped != weaponId) {
                weaponId = clamped;
                invalidate();
            }
        }

        @Override
        protected void onDraw(Canvas canvas) {
            float w = getWidth();
            float h = getHeight();
            float cx = w / 2f;
            float cy = h / 2f;
            float size = Math.min(w, h);
            Bitmap bmp = getIconBitmap(getContext(), weaponId);
            if (bmp != null && !bmp.isRecycled()) {
                if (framed) {
                    float pad = density * 2f;
                    paint.setStyle(Paint.Style.FILL);
                    paint.setColor(Color.argb(215, 14, 20, 16));
                    canvas.drawRoundRect(new RectF(pad, pad, w - pad, h - pad), density * 10f, density * 10f, paint);
                    paint.setStyle(Paint.Style.STROKE);
                    paint.setStrokeWidth(density * 1.8f);
                    paint.setColor(Color.rgb(86, 224, 106));
                    canvas.drawRoundRect(new RectF(pad, pad, w - pad, h - pad), density * 10f, density * 10f, paint);
                }
                float inset = framed ? density * 4f : density * 1f;
                float side = Math.max(4f, size - inset * 2f);
                dstRect.set(cx - side / 2f, cy - side / 2f, cx + side / 2f, cy + side / 2f);
                canvas.drawBitmap(bmp, null, dstRect, paint);
                return;
            }
            if (framed) {
                float r = size / 2f - density * 2f;
                paint.setStyle(Paint.Style.FILL);
                paint.setColor(Color.argb(215, 16, 22, 18));
                canvas.drawCircle(cx, cy, r, paint);
                paint.setStyle(Paint.Style.STROKE);
                paint.setStrokeWidth(density * 2.5f);
                paint.setColor(Color.WHITE);
                canvas.drawCircle(cx, cy, r, paint);
                paint.setStrokeWidth(density * 1.2f);
                paint.setColor(Color.rgb(86, 224, 106));
                canvas.drawCircle(cx, cy, r - density * 3f, paint);
            }
            drawCjWeaponSilhouette(canvas, paint, weaponId, cx, cy, size * (framed ? 0.80f : 0.94f));
        }
    }

    static final class CjWantedStarsView extends View {
        private final float density;
        private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint strokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private int stars = 0;

        CjWantedStarsView(Context context, float density) {
            super(context);
            this.density = density;
            fillPaint.setStyle(Paint.Style.FILL);
            strokePaint.setStyle(Paint.Style.STROKE);
            strokePaint.setStrokeWidth(density * 1.1f);
            strokePaint.setColor(Color.BLACK);
        }

        void setStars(int count) {
            int c = Math.max(0, Math.min(6, count));
            if (c != stars) {
                stars = c;
                invalidate();
            }
        }

        @Override
        protected void onDraw(Canvas canvas) {
            float w = getWidth();
            float h = getHeight();
            float cellW = w / 6f;
            float r = Math.min(cellW * 0.44f, h * 0.46f);
            float cy = h / 2f;
            for (int i = 0; i < 6; i++) {
                float cx = cellW * i + cellW * 0.5f;
                Path star = buildStarPath(cx, cy, r, r * 0.44f);
                fillPaint.setColor(i < stars
                        ? Color.rgb(248, 226, 120)
                        : Color.argb(72, 190, 200, 195));
                canvas.drawPath(star, fillPaint);
                canvas.drawPath(star, strokePaint);
            }
        }

        private static Path buildStarPath(float cx, float cy, float outerR, float innerR) {
            Path p = new Path();
            for (int i = 0; i < 10; i++) {
                double angle = Math.toRadians(-90 + i * 36);
                float rad = (i % 2 == 0) ? outerR : innerR;
                float x = cx + (float) (Math.cos(angle) * rad);
                float y = cy + (float) (Math.sin(angle) * rad);
                if (i == 0)
                    p.moveTo(x, y);
                else
                    p.lineTo(x, y);
            }
            p.close();
            return p;
        }
    }

    static final class CjFireButtonView extends View {
        private final float density;
        private final float opacityFactor;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private int weaponId = 0;
        private boolean pressedVisual = false;

        CjFireButtonView(Context context, float density, float opacityFactor) {
            super(context);
            this.density = density;
            this.opacityFactor = opacityFactor;
            setClickable(true);
            textPaint.setTextAlign(Paint.Align.CENTER);
            textPaint.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
        }

        void setWeaponId(int id) {
            int clamped = Math.max(0, Math.min(6, id));
            if (clamped != weaponId) {
                weaponId = clamped;
                invalidate();
            }
        }

        void setPressedVisual(boolean pressed) {
            if (pressed != pressedVisual) {
                pressedVisual = pressed;
                invalidate();
            }
        }

        private int alpha(int base) {
            return Math.round(base * opacityFactor);
        }

        @Override
        protected void onDraw(Canvas canvas) {
            float w = getWidth();
            float h = getHeight();
            float cx = w / 2f;
            float cy = h / 2f;
            float r = Math.min(w, h) / 2f - density * 2f;
            boolean isGun = (weaponId >= 2);

            paint.setStyle(Paint.Style.FILL);
            if (pressedVisual) {
                paint.setColor(Color.argb(alpha(235), isGun ? 235 : 56, isGun ? 72 : 176, isGun ? 42 : 74));
            } else {
                paint.setColor(Color.argb(alpha(175), 14, 18, 16));
            }
            canvas.drawCircle(cx, cy, r, paint);

            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(density * 2.2f);
            paint.setColor(pressedVisual ? Color.WHITE
                    : (isGun ? Color.argb(alpha(240), 255, 118, 72) : Color.argb(alpha(240), 86, 224, 106)));
            canvas.drawCircle(cx, cy, r, paint);

            float iconCy = cy - density * 5f;
            if (isGun) {
                // Crisp GTA SA crosshair reticle
                float cr = r * 0.36f;
                paint.setStyle(Paint.Style.STROKE);
                paint.setStrokeWidth(density * 2f);
                paint.setColor(Color.WHITE);
                canvas.drawCircle(cx, iconCy, cr, paint);
                float tick = cr * 0.55f;
                canvas.drawLine(cx - cr - tick, iconCy, cx - cr * 0.45f, iconCy, paint);
                canvas.drawLine(cx + cr * 0.45f, iconCy, cx + cr + tick, iconCy, paint);
                canvas.drawLine(cx, iconCy - cr - tick, cx, iconCy - cr * 0.45f, paint);
                canvas.drawLine(cx, iconCy + cr * 0.45f, cx, iconCy + cr + tick, paint);
                paint.setStyle(Paint.Style.FILL);
                paint.setColor(Color.rgb(255, 72, 64));
                canvas.drawCircle(cx, iconCy, density * 2.2f, paint);
            } else {
                drawCjWeaponSilhouette(canvas, paint, weaponId, cx, iconCy, r * 0.95f);
            }

            textPaint.setColor(Color.WHITE);
            textPaint.setTextSize(density * 9.5f);
            canvas.drawText(isGun ? "FIRE" : (weaponId == 1 ? "SWING" : "PUNCH"),
                    cx, cy + r * 0.66f, textPaint);
        }
    }

    // Authentic GTA San Andreas aiming reticle & Green->Yellow->Red target lock-on ring.
    // Strictly non-interactive (clickable=false, no onTouchEvent) so it never blocks touches!
    static final class CjAimReticleView extends View {
        private final float density;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint strokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final RectF arcRect = new RectF();
        private boolean shown = false;
        private boolean hasLock = false;
        private int hpPct = 100;
        private float normX = 0.5f;
        private float normY = 0.44f;

        CjAimReticleView(Context context, float density) {
            super(context);
            this.density = density;
            setClickable(false);
            setFocusable(false);
            strokePaint.setStyle(Paint.Style.STROKE);
            strokePaint.setStrokeCap(Paint.Cap.ROUND);
        }

        void updateReticle(boolean lock, int hp, float nx, float ny) {
            boolean changed = !shown || lock != hasLock || hp != hpPct
                    || Math.abs(nx - normX) > 0.002f || Math.abs(ny - normY) > 0.002f;
            shown = true;
            hasLock = lock;
            hpPct = hp;
            normX = nx;
            normY = ny;
            if (getVisibility() != VISIBLE)
                setVisibility(VISIBLE);
            if (changed)
                invalidate();
        }

        void hideReticle() {
            shown = false;
            if (getVisibility() != GONE)
                setVisibility(GONE);
        }

        @Override
        protected void onDraw(Canvas canvas) {
            if (!shown)
                return;
            float w = getWidth();
            float h = getHeight();
            if (w <= 0f || h <= 0f)
                return;

            if (hasLock) {
                float margin = density * 36f;
                float cx = Math.max(margin, Math.min(w - margin, normX * w));
                float cy = Math.max(margin, Math.min(h - margin, normY * h));
                float outerR = density * 28f;
                float innerR = density * 17f;

                int ringCol;
                if (hpPct >= 60)
                    ringCol = Color.rgb(68, 232, 92);   // GTA SA Healthy Green
                else if (hpPct >= 30)
                    ringCol = Color.rgb(255, 212, 59);  // GTA SA Mid-HP Yellow
                else
                    ringCol = Color.rgb(255, 59, 48);   // GTA SA Critical Red

                // Outer segmented health arc (black backing + colored health sweep)
                arcRect.set(cx - outerR, cy - outerR, cx + outerR, cy + outerR);
                strokePaint.setColor(Color.argb(190, 0, 0, 0));
                strokePaint.setStrokeWidth(density * 5.2f);
                canvas.drawCircle(cx, cy, outerR, strokePaint);

                strokePaint.setColor(ringCol);
                strokePaint.setStrokeWidth(density * 3.0f);
                float sweep = Math.max(18f, 360f * (hpPct / 100f));
                canvas.drawArc(arcRect, -90f, sweep, false, strokePaint);

                // Iconic GTA SA 3 inward-pointing target lock triangles (120 deg apart)
                float triBase = density * 6.5f;
                for (int i = 0; i < 3; i++) {
                    double a = Math.toRadians(-90.0 + i * 120.0);
                    float cosA = (float) Math.cos(a);
                    float sinA = (float) Math.sin(a);
                    float perpX = -sinA;
                    float perpY = cosA;
                    float tipX = cx + cosA * (innerR - density * 3f);
                    float tipY = cy + sinA * (innerR - density * 3f);
                    float baseR = outerR + density * 6.5f;
                    float bx1 = cx + cosA * baseR + perpX * triBase;
                    float by1 = cy + sinA * baseR + perpY * triBase;
                    float bx2 = cx + cosA * baseR - perpX * triBase;
                    float by2 = cy + sinA * baseR - perpY * triBase;

                    Path tri = new Path();
                    tri.moveTo(tipX, tipY);
                    tri.lineTo(bx1, by1);
                    tri.lineTo(bx2, by2);
                    tri.close();

                    paint.setStyle(Paint.Style.FILL);
                    paint.setColor(ringCol);
                    canvas.drawPath(tri, paint);

                    strokePaint.setColor(Color.BLACK);
                    strokePaint.setStrokeWidth(density * 1.4f);
                    canvas.drawPath(tri, strokePaint);
                }

                // Crisp center lock dot
                paint.setStyle(Paint.Style.FILL);
                paint.setColor(Color.BLACK);
                canvas.drawCircle(cx, cy, density * 3.4f, paint);
                paint.setColor(ringCol);
                canvas.drawCircle(cx, cy, density * 2.0f, paint);
            } else {
                // Free-aim GTA San Andreas center crosshair
                float cx = w * 0.5f;
                float cy = h * 0.44f;
                float r = density * 17f;
                float tick = density * 8f;

                strokePaint.setColor(Color.argb(180, 0, 0, 0));
                strokePaint.setStrokeWidth(density * 4.0f);
                canvas.drawCircle(cx, cy, r, strokePaint);
                canvas.drawLine(cx - r - tick, cy, cx - r * 0.45f, cy, strokePaint);
                canvas.drawLine(cx + r * 0.45f, cy, cx + r + tick, cy, strokePaint);
                canvas.drawLine(cx, cy - r - tick, cx, cy - r * 0.45f, strokePaint);
                canvas.drawLine(cx, cy + r * 0.45f, cx, cy + r + tick, strokePaint);

                strokePaint.setColor(Color.WHITE);
                strokePaint.setStrokeWidth(density * 2.0f);
                canvas.drawCircle(cx, cy, r, strokePaint);
                canvas.drawLine(cx - r - tick, cy, cx - r * 0.45f, cy, strokePaint);
                canvas.drawLine(cx + r * 0.45f, cy, cx + r + tick, cy, strokePaint);
                canvas.drawLine(cx, cy - r - tick, cx, cy - r * 0.45f, strokePaint);
                canvas.drawLine(cx, cy + r * 0.45f, cx, cy + r + tick, strokePaint);

                paint.setStyle(Paint.Style.FILL);
                paint.setColor(Color.rgb(255, 68, 60));
                canvas.drawCircle(cx, cy, density * 2.4f, paint);
            }
        }
    }
}
