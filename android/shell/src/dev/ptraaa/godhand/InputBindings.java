package dev.ptraaa.godhand;

import android.content.SharedPreferences;
import android.view.KeyEvent;
import android.view.MotionEvent;

import java.util.HashMap;
import java.util.Map;

// Keyboard & Mouse bindings and tuning preferences, persisted in SharedPreferences.
// Binding encoding (single int):
//   0         = Unbound (CODE_NONE)
//   > 0       = Android KeyEvent.KEYCODE_*
//   < 0       = Virtual mouse button / wheel codes below
public final class InputBindings {
    public static final int CODE_NONE = 0;

    public static final int MOUSE_LEFT = -1;
    public static final int MOUSE_RIGHT = -2;
    public static final int MOUSE_MIDDLE = -3;
    public static final int MOUSE_BACK = -4;
    public static final int MOUSE_FORWARD = -5;
    public static final int MOUSE_WHEEL_UP = -6;
    public static final int MOUSE_WHEEL_DOWN = -7;

    // Mouse & Controller tuning preference keys.
    public static final String KEY_MOUSE_MODE = "set_mouse_mode";
    public static final String KEY_MOUSE_SENS = "set_mouse_sens";
    public static final String KEY_MOUSE_INVERT_X = "set_mouse_inv_x";
    public static final String KEY_PAD_DEADZONE = "set_pad_deadzone";
    public static final String KEY_PAD_SWAP_STICKS = "set_pad_swap_sticks";
    public static final String KEY_PAD_SPRINT_ASSIST = "set_pad_sprint_assist";

    public static final String MOUSE_MODE_TURN = "turn";
    public static final String MOUSE_MODE_DODGE = "dodge";
    public static final String MOUSE_MODE_OFF = "off";
    public static final String[] MOUSE_MODE_VALUES = {MOUSE_MODE_TURN, MOUSE_MODE_DODGE, MOUSE_MODE_OFF};

    public static final String[] MOUSE_SENS_VALUES = {"low", "med", "high", "vhigh"};
    public static final String[] PAD_DEADZONE_VALUES = {"10", "15", "20", "25"};

    // Bindable keyboard & mouse actions.
    public static final String ACT_MOVE_UP = "MOVE_UP";
    public static final String ACT_MOVE_DOWN = "MOVE_DOWN";
    public static final String ACT_MOVE_LEFT = "MOVE_LEFT";
    public static final String ACT_MOVE_RIGHT = "MOVE_RIGHT";
    public static final String ACT_SPRINT = "SPRINT";

    public static final String ACT_SQUARE = "SQUARE";
    public static final String ACT_TRIANGLE = "TRIANGLE";
    public static final String ACT_CROSS = "CROSS";
    public static final String ACT_CIRCLE = "CIRCLE";
    public static final String ACT_DODGE_SMART = "DODGE_SMART";
    public static final String ACT_L1 = "L1";
    public static final String ACT_R1 = "R1";
    public static final String ACT_L2 = "L2";
    public static final String ACT_R2 = "R2";
    public static final String ACT_START = "START";
    public static final String ACT_SELECT = "SELECT";

    public static final String ACT_DODGE_UP = "DODGE_UP";
    public static final String ACT_DODGE_DOWN = "DODGE_DOWN";
    public static final String ACT_DODGE_LEFT = "DODGE_LEFT";
    public static final String ACT_DODGE_RIGHT = "DODGE_RIGHT";

    public static final String ACT_DPAD_UP = "DPAD_UP";
    public static final String ACT_DPAD_DOWN = "DPAD_DOWN";
    public static final String ACT_DPAD_LEFT = "DPAD_LEFT";
    public static final String ACT_DPAD_RIGHT = "DPAD_RIGHT";
    public static final String ACT_L3 = "L3";
    public static final String ACT_R3 = "R3";

    public static final String ACT_QUICK_MENU = "QUICK_MENU";

    public static final class ActionDef {
        public final String id;
        public final String label;
        public final String section;
        public final int defaultCode;

        ActionDef(String id, String label, String section, int defaultCode) {
            this.id = id;
            this.label = label;
            this.section = section;
            this.defaultCode = defaultCode;
        }
    }

    public static final ActionDef[] KB_ACTIONS = {
            new ActionDef(ACT_MOVE_UP, "Move Forward (L-Stick Up)", "MOVEMENT", KeyEvent.KEYCODE_W),
            new ActionDef(ACT_MOVE_DOWN, "Move Back (L-Stick Down)", "MOVEMENT", KeyEvent.KEYCODE_S),
            new ActionDef(ACT_MOVE_LEFT, "Move Left (L-Stick Left)", "MOVEMENT", KeyEvent.KEYCODE_A),
            new ActionDef(ACT_MOVE_RIGHT, "Move Right (L-Stick Right)", "MOVEMENT", KeyEvent.KEYCODE_D),
            new ActionDef(ACT_SPRINT, "Sprint / Dash Assist", "MOVEMENT", KeyEvent.KEYCODE_SHIFT_LEFT),

            new ActionDef(ACT_SQUARE, "Hit / Main Combo (Square)", "COMBAT & ACTIONS", MOUSE_LEFT),
            new ActionDef(ACT_TRIANGLE, "Attack 2 (Triangle)", "COMBAT & ACTIONS", MOUSE_RIGHT),
            new ActionDef(ACT_CROSS, "Attack 3 (Cross)", "COMBAT & ACTIONS", KeyEvent.KEYCODE_F),
            new ActionDef(ACT_CIRCLE, "Use / Action / Kick (Circle)", "COMBAT & ACTIONS", KeyEvent.KEYCODE_E),
            new ActionDef(ACT_DODGE_SMART, "Smart Dodge (Duck / WASD)", "COMBAT & ACTIONS", KeyEvent.KEYCODE_SPACE),
            new ActionDef(ACT_L1, "Quick Turn 180\u00b0 (L1)", "COMBAT & ACTIONS", KeyEvent.KEYCODE_Q),
            new ActionDef(ACT_R1, "Roulette (R1)", "COMBAT & ACTIONS", KeyEvent.KEYCODE_R),
            new ActionDef(ACT_L2, "Taunt (L2)", "COMBAT & ACTIONS", KeyEvent.KEYCODE_T),
            new ActionDef(ACT_R2, "God Hand Unleash (R2)", "COMBAT & ACTIONS", KeyEvent.KEYCODE_G),
            new ActionDef(ACT_START, "Start / Pause", "COMBAT & ACTIONS", KeyEvent.KEYCODE_ENTER),
            new ActionDef(ACT_SELECT, "Map / Select", "COMBAT & ACTIONS", KeyEvent.KEYCODE_M),

            new ActionDef(ACT_DODGE_UP, "Dodge Duck (R-Stick Up)", "4-WAY DODGE (RIGHT STICK)", KeyEvent.KEYCODE_I),
            new ActionDef(ACT_DODGE_DOWN, "Dodge Backflip (R-Stick Down)", "4-WAY DODGE (RIGHT STICK)", KeyEvent.KEYCODE_K),
            new ActionDef(ACT_DODGE_LEFT, "Dodge Slip Left (R-Stick Left)", "4-WAY DODGE (RIGHT STICK)", KeyEvent.KEYCODE_J),
            new ActionDef(ACT_DODGE_RIGHT, "Dodge Slip Right (R-Stick Right)", "4-WAY DODGE (RIGHT STICK)", KeyEvent.KEYCODE_L),

            new ActionDef(ACT_DPAD_UP, "D-Pad Up", "D-PAD & STICK CLICKS", KeyEvent.KEYCODE_DPAD_UP),
            new ActionDef(ACT_DPAD_DOWN, "D-Pad Down", "D-PAD & STICK CLICKS", KeyEvent.KEYCODE_DPAD_DOWN),
            new ActionDef(ACT_DPAD_LEFT, "D-Pad Left", "D-PAD & STICK CLICKS", KeyEvent.KEYCODE_DPAD_LEFT),
            new ActionDef(ACT_DPAD_RIGHT, "D-Pad Right", "D-PAD & STICK CLICKS", KeyEvent.KEYCODE_DPAD_RIGHT),
            new ActionDef(ACT_L3, "L3 (Left Stick Click)", "D-PAD & STICK CLICKS", KeyEvent.KEYCODE_Z),
            new ActionDef(ACT_R3, "R3 (Right Stick Click)", "D-PAD & STICK CLICKS", KeyEvent.KEYCODE_X),

            new ActionDef(ACT_QUICK_MENU, "In-Game Quick Menu", "SYSTEM", KeyEvent.KEYCODE_ESCAPE),
    };

    private InputBindings() {
    }

    public static String prefKeyKb(String actionId) {
        return "map_kb_" + actionId;
    }

    public static int defaultKbCode(String actionId) {
        for (ActionDef def : KB_ACTIONS)
            if (def.id.equals(actionId))
                return def.defaultCode;
        return CODE_NONE;
    }

    public static String actionLabel(String actionId) {
        for (ActionDef def : KB_ACTIONS)
            if (def.id.equals(actionId))
                return def.label;
        return actionId;
    }

    public static int kbCode(SharedPreferences prefs, String actionId) {
        String key = prefKeyKb(actionId);
        if (!prefs.contains(key))
            return defaultKbCode(actionId);
        return prefs.getInt(key, CODE_NONE);
    }

    // Loads actionId -> code map for fast lookup and code -> actionId reverse map.
    public static Map<String, Integer> loadActionToCode(SharedPreferences prefs) {
        Map<String, Integer> map = new HashMap<>();
        for (ActionDef def : KB_ACTIONS)
            map.put(def.id, kbCode(prefs, def.id));
        return map;
    }

    public static Map<Integer, String> loadCodeToAction(SharedPreferences prefs) {
        Map<Integer, String> map = new HashMap<>();
        for (ActionDef def : KB_ACTIONS) {
            int code = kbCode(prefs, def.id);
            if (code != CODE_NONE)
                map.put(code, def.id);
        }
        return map;
    }

    // Saves a binding for actionId; clears any duplicate action that previously owned `code`.
    // Returns the label of any cleared conflicting action, or null if none.
    public static String saveKbBinding(SharedPreferences prefs, String actionId, int code) {
        String clearedLabel = null;
        SharedPreferences.Editor ed = prefs.edit();
        if (code != CODE_NONE) {
            for (ActionDef def : KB_ACTIONS) {
                if (!def.id.equals(actionId) && kbCode(prefs, def.id) == code) {
                    ed.putInt(prefKeyKb(def.id), CODE_NONE);
                    clearedLabel = def.label;
                }
            }
        }
        ed.putInt(prefKeyKb(actionId), code).apply();
        return clearedLabel;
    }

    public static void resetKbDefaults(SharedPreferences prefs) {
        SharedPreferences.Editor ed = prefs.edit();
        for (ActionDef def : KB_ACTIONS)
            ed.remove(prefKeyKb(def.id));
        ed.remove(KEY_MOUSE_MODE);
        ed.remove(KEY_MOUSE_SENS);
        ed.remove(KEY_MOUSE_INVERT_X);
        ed.apply();
    }

    public static String mouseModeLabel(String mode) {
        if (MOUSE_MODE_DODGE.equals(mode))
            return "Dodge (Right Stick Flick)";
        if (MOUSE_MODE_OFF.equals(mode))
            return "Off (Buttons & Wheel Only)";
        return "Turn (Left Stick X)";
    }

    public static String mouseSensLabel(String sens) {
        if ("low".equals(sens))
            return "Low";
        if ("high".equals(sens))
            return "High";
        if ("vhigh".equals(sens))
            return "Very High";
        return "Medium";
    }

    // Horizontal mouse speed (px/sec) that reaches full 1.0 stick turn speed.
    public static float mouseTurnFullSpeedPx(String sens) {
        if ("low".equals(sens))
            return 1100f;
        if ("high".equals(sens))
            return 360f;
        if ("vhigh".equals(sens))
            return 200f;
        return 620f;
    }

    public static float mouseDodgeThresholdPx(String sens) {
        if ("low".equals(sens))
            return 72f;
        if ("high".equals(sens))
            return 30f;
        if ("vhigh".equals(sens))
            return 20f;
        return 46f;
    }

    public static float padDeadzoneValue(SharedPreferences prefs) {
        String s = prefs.getString(KEY_PAD_DEADZONE, "15");
        try {
            return Math.max(0.05f, Math.min(0.40f, Integer.parseInt(s) / 100f));
        } catch (Throwable ignored) {
            return 0.15f;
        }
    }

    // Converts a MotionEvent mouse button bit (BUTTON_PRIMARY, etc.) into our negative mouse code.
    public static int mouseCodeForButtonBit(int buttonBit) {
        switch (buttonBit) {
            case MotionEvent.BUTTON_PRIMARY:
                return MOUSE_LEFT;
            case MotionEvent.BUTTON_SECONDARY:
            case MotionEvent.BUTTON_STYLUS_PRIMARY:
                return MOUSE_RIGHT;
            case MotionEvent.BUTTON_TERTIARY:
            case MotionEvent.BUTTON_STYLUS_SECONDARY:
                return MOUSE_MIDDLE;
            case MotionEvent.BUTTON_BACK:
                return MOUSE_BACK;
            case MotionEvent.BUTTON_FORWARD:
                return MOUSE_FORWARD;
            default:
                return CODE_NONE;
        }
    }

    public static String codeLabel(int code) {
        if (code == CODE_NONE)
            return "Unbound";
        switch (code) {
            case MOUSE_LEFT:
                return "LMB (Left Click)";
            case MOUSE_RIGHT:
                return "RMB (Right Click)";
            case MOUSE_MIDDLE:
                return "MMB (Middle Click)";
            case MOUSE_BACK:
                return "Mouse 4 (Back)";
            case MOUSE_FORWARD:
                return "Mouse 5 (Forward)";
            case MOUSE_WHEEL_UP:
                return "Wheel Up";
            case MOUSE_WHEEL_DOWN:
                return "Wheel Down";
            case KeyEvent.KEYCODE_SPACE:
                return "Space";
            case KeyEvent.KEYCODE_ENTER:
            case KeyEvent.KEYCODE_NUMPAD_ENTER:
                return "Enter";
            case KeyEvent.KEYCODE_ESCAPE:
                return "Esc";
            case KeyEvent.KEYCODE_TAB:
                return "Tab";
            case KeyEvent.KEYCODE_DEL:
                return "Backspace";
            case KeyEvent.KEYCODE_FORWARD_DEL:
                return "Delete";
            case KeyEvent.KEYCODE_SHIFT_LEFT:
                return "L-Shift";
            case KeyEvent.KEYCODE_SHIFT_RIGHT:
                return "R-Shift";
            case KeyEvent.KEYCODE_CTRL_LEFT:
                return "L-Ctrl";
            case KeyEvent.KEYCODE_CTRL_RIGHT:
                return "R-Ctrl";
            case KeyEvent.KEYCODE_ALT_LEFT:
                return "L-Alt";
            case KeyEvent.KEYCODE_ALT_RIGHT:
                return "R-Alt";
            case KeyEvent.KEYCODE_DPAD_UP:
                return "Arrow Up";
            case KeyEvent.KEYCODE_DPAD_DOWN:
                return "Arrow Down";
            case KeyEvent.KEYCODE_DPAD_LEFT:
                return "Arrow Left";
            case KeyEvent.KEYCODE_DPAD_RIGHT:
                return "Arrow Right";
            case KeyEvent.KEYCODE_GRAVE:
                return "` (Tilde)";
            case KeyEvent.KEYCODE_MINUS:
                return "-";
            case KeyEvent.KEYCODE_EQUALS:
                return "=";
            case KeyEvent.KEYCODE_LEFT_BRACKET:
                return "[";
            case KeyEvent.KEYCODE_RIGHT_BRACKET:
                return "]";
            case KeyEvent.KEYCODE_BACKSLASH:
                return "\\";
            case KeyEvent.KEYCODE_SEMICOLON:
                return ";";
            case KeyEvent.KEYCODE_APOSTROPHE:
                return "'";
            case KeyEvent.KEYCODE_COMMA:
                return ",";
            case KeyEvent.KEYCODE_PERIOD:
                return ".";
            case KeyEvent.KEYCODE_SLASH:
                return "/";
            default:
                break;
        }
        String raw = KeyEvent.keyCodeToString(code);
        if (raw == null || raw.isEmpty())
            return "Key " + code;
        if (raw.startsWith("KEYCODE_"))
            raw = raw.substring("KEYCODE_".length());
        return raw.replace('_', ' ');
    }
}
