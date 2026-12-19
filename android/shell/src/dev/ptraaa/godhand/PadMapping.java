package dev.ptraaa.godhand;

import android.content.SharedPreferences;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;

import java.util.ArrayList;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;

// Milestone 5 + universal controller remapping & Auto-Map.
// Every on-screen button and every physical-gamepad button (standard Android
// gamepad keys, generic USB HID BUTTON_1..16 / C / Z, triggers, D-pad, and
// raw Linux evdev scanCodes SCAN_* / KEY_*) can be pointed at any PS2 control.
// Choices live in SharedPreferences ("map_touch_<control>" / "map_pad_<key>"),
// editable live from the in-game Quick Menu (and in the launcher's Developer
// REMAP section). The native side is untouched: TouchPad pushes one merged
// bitmask + axes through the JNI bridge.
//
// Targets are the seam's controls. L2/R2 are special: in the port's bindings
// they are analog trigger AXES, not bits, so a target of L2/R2 writes the
// matching trigger instead of a bit (targetBit returns -1).
// DODGE_SMART triggers a 1-button directional dodge flick (Right Stick), and
// NONE disables a physical button.
public final class PadMapping {
    public static final String LEFT_TRIGGER = "L2";
    public static final String RIGHT_TRIGGER = "R2";
    public static final String DODGE_SMART = "DODGE_SMART";
    public static final String NONE = "NONE";

    public static final String KEY_PAD_PROFILE = "map_pad_profile";
    public static final String KEY_PAD_EXTRA_KEYS = "map_pad_extra_keys";

    // Auto-Map / Preset IDs.
    public static final String PRESET_STANDARD = "standard";
    public static final String PRESET_GENERIC_PS = "generic_ps";
    public static final String PRESET_GENERIC_PS2_ALT = "generic_ps2_alt";
    public static final String PRESET_GENERIC_DINPUT = "generic_dinput";
    public static final String PRESET_SWITCH = "switch";

    public static final String[] PRESET_IDS = {
            PRESET_STANDARD,
            PRESET_GENERIC_PS,
            PRESET_GENERIC_PS2_ALT,
            PRESET_GENERIC_DINPUT,
            PRESET_SWITCH,
    };
    public static final String[] PRESET_LABELS = {
            "Standard (Xbox / PlayStation / Android)",
            "Generic USB - PS-Style (Microntek / DragonRise)",
            "Generic USB - PS2 Adapter (Twin USB, L2/R2 on 5/6)",
            "Generic USB - DirectInput (Logitech / ShanWan)",
            "Nintendo Switch (Pro / Joy-Con Positional)",
    };

    // The cycle order in the settings UI (and in-game Controller Config order).
    public static final String[] TARGETS = {
            "SQUARE", "TRIANGLE", "CROSS", "CIRCLE",
            "L1", "R1", "L2", "R2",
            "DODGE_SMART",
            "START", "SELECT",
            "L3", "R3",
            "DPAD_UP", "DPAD_DOWN", "DPAD_LEFT", "DPAD_RIGHT",
            "NONE",
    };
    private static final String[] TARGET_LABELS = {
            "Square", "Triangle", "Cross", "Circle",
            "L1", "R1", "L2", "R2",
            "Smart Dodge",
            "Start", "Select",
            "L3", "R3",
            "D-pad up", "D-pad down", "D-pad left", "D-pad right",
            "Unbound",
    };
    private static final String[] TARGET_GAME_LABELS = {
            "Hit / Main Combo (Square)",
            "Attack 2 (Triangle)",
            "Attack 3 (Cross)",
            "Use / Action / Kick (Circle)",
            "Quick Turn 180\u00b0 (L1)",
            "Roulette (R1)",
            "Taunt (L2)",
            "God Hand Unleash (R2)",
            "Smart Dodge (1-Button)",
            "Start / Pause",
            "Map / Select",
            "L3 (Stick Click / Vex Summon)",
            "R3 (Stick Click / Vex Cycle)",
            "D-Pad Up",
            "D-Pad Down",
            "D-Pad Left",
            "D-Pad Right",
            "Unbound",
    };

    // Remappable touch controls (the two sticks are layout-only).
    public static final String[] TOUCH_CONTROLS = {
            "btn_triangle", "btn_circle", "btn_cross", "btn_square",
            "btn_l1", "btn_l2", "btn_r1", "btn_r2", "btn_start", "btn_select",
            "btn_dpad_up", "btn_dpad_down", "btn_dpad_left", "btn_dpad_right",
            "btn_l3", "btn_r3",
    };
    private static final String[] TOUCH_LABELS = {
            "Triangle button", "Circle button", "Cross button", "Square button",
            "L1 button", "L2 button", "R1 button", "R2 button", "Start button", "Select button",
            "D-pad up button", "D-pad down button", "D-pad left button", "D-pad right button",
            "L3 button", "R3 button",
    };
    private static final String[] TOUCH_DEFAULTS = {
            "TRIANGLE", "CIRCLE", "CROSS", "SQUARE",
            "L1", "L2", "R1", "R2", "START", "SELECT",
            "DPAD_UP", "DPAD_DOWN", "DPAD_LEFT", "DPAD_RIGHT",
            "L3", "R3",
    };

    // Built-in physical-gamepad buttons: standard Android gamepad keys, shared
    // D-pad, and generic USB HID joystick buttons (BUTTON_1..16, C, Z).
    // Standard and generic families carry independent out-of-the-box defaults
    // so both Xbox/PlayStation and Generic USB controllers (Microntek,
    // DragonRise, Twin USB, etc.) work immediately without setup.
    public static final String[] PAD_KEYS = {
            "A", "B", "X", "Y",
            "L1", "R1", "L2", "R2",
            "L3", "R3",
            "START", "SELECT",
            "DPAD_UP", "DPAD_DOWN", "DPAD_LEFT", "DPAD_RIGHT",
            "BTN_1", "BTN_2", "BTN_3", "BTN_4",
            "BTN_5", "BTN_6", "BTN_7", "BTN_8",
            "BTN_9", "BTN_10", "BTN_11", "BTN_12",
            "BTN_13", "BTN_14", "BTN_15", "BTN_16",
            "C", "Z",
    };
    private static final String[] PAD_KEY_LABELS = {
            "A / Cross", "B / Circle", "X / Square", "Y / Triangle",
            "LB / L1", "RB / R1", "LT / L2", "RT / R2",
            "L3 (Left Stick)", "R3 (Right Stick)",
            "Start / Menu", "Select / View",
            "D-Pad Up", "D-Pad Down", "D-Pad Left", "D-Pad Right",
            "Button 1", "Button 2", "Button 3", "Button 4",
            "Button 5", "Button 6", "Button 7", "Button 8",
            "Button 9", "Button 10", "Button 11", "Button 12",
            "Button 13", "Button 14", "Button 15", "Button 16",
            "Button C", "Button Z",
    };
    private static final String[] PAD_DEFAULTS = {
            "CROSS", "CIRCLE", "SQUARE", "TRIANGLE",
            "L1", "R1", "L2", "R2",
            "L3", "R3",
            "START", "SELECT",
            "DPAD_UP", "DPAD_DOWN", "DPAD_LEFT", "DPAD_RIGHT",
            // Generic USB PS-style defaults (Microntek / DragonRise USB Joystick):
            // 1=Triangle, 2=Circle, 3=Cross, 4=Square, 5=L1, 6=R1, 7=L2, 8=R2,
            // 9=Select, 10=Start, 11=L3, 12=R3.
            "TRIANGLE", "CIRCLE", "CROSS", "SQUARE",
            "L1", "R1", "L2", "R2",
            "SELECT", "START", "L3", "R3",
            "NONE", "NONE", "NONE", "NONE",
            "NONE", "NONE",
    };

    public static final class DetectedController {
        public final int deviceId;
        public final String name;
        public final String preset;
        public final String typeLabel;
        public final boolean usesGenericButtons;
        public final int vendorId;
        public final int productId;

        public DetectedController(int deviceId, String name, String preset, String typeLabel,
                                  boolean usesGenericButtons, int vendorId, int productId) {
            this.deviceId = deviceId;
            this.name = name;
            this.preset = preset;
            this.typeLabel = typeLabel;
            this.usesGenericButtons = usesGenericButtons;
            this.vendorId = vendorId;
            this.productId = productId;
        }
    }

    private PadMapping() {
    }

    public static String prefKeyTouch(String control) {
        return "map_touch_" + control;
    }

    public static String prefKeyPad(String key) {
        return "map_pad_" + key;
    }

    public static boolean isDpadKey(String key) {
        return "DPAD_UP".equals(key) || "DPAD_DOWN".equals(key)
                || "DPAD_LEFT".equals(key) || "DPAD_RIGHT".equals(key);
    }

    public static boolean isStandardPadKey(String key) {
        if (key == null)
            return false;
        switch (key) {
            case "A":
            case "B":
            case "X":
            case "Y":
            case "L1":
            case "R1":
            case "L2":
            case "R2":
            case "L3":
            case "R3":
            case "START":
            case "SELECT":
                return true;
            default:
                return false;
        }
    }

    public static boolean isGenericPadKey(String key) {
        return key != null && !isStandardPadKey(key) && !isDpadKey(key);
    }

    public static boolean isBuiltInPadKey(String key) {
        for (String k : PAD_KEYS)
            if (k.equals(key))
                return true;
        return false;
    }

    public static boolean isGenericPreset(String preset) {
        return PRESET_GENERIC_PS.equals(preset)
                || PRESET_GENERIC_PS2_ALT.equals(preset)
                || PRESET_GENERIC_DINPUT.equals(preset);
    }

    public static String presetLabel(String preset) {
        for (int i = 0; i < PRESET_IDS.length; i++)
            if (PRESET_IDS[i].equals(preset))
                return PRESET_LABELS[i];
        return PRESET_LABELS[0];
    }

    public static String touchLabel(String control) {
        for (int i = 0; i < TOUCH_CONTROLS.length; i++)
            if (TOUCH_CONTROLS[i].equals(control))
                return TOUCH_LABELS[i];
        return control;
    }

    public static String padKeyLabel(String key) {
        if (key == null)
            return "Unknown";
        for (int i = 0; i < PAD_KEYS.length; i++)
            if (PAD_KEYS[i].equals(key))
                return PAD_KEY_LABELS[i];
        if (key.startsWith("SCAN_"))
            return "Raw Btn #" + key.substring(5);
        if (key.startsWith("KEY_")) {
            try {
                int kc = Integer.parseInt(key.substring(4));
                String name = KeyEvent.keyCodeToString(kc);
                if (name != null && name.startsWith("KEYCODE_")) {
                    name = name.substring("KEYCODE_".length()).replace('_', ' ');
                    return "Key " + name;
                }
            } catch (Throwable ignored) {
            }
            return "Key #" + key.substring(4);
        }
        return key;
    }

    public static String defaultTouchTarget(String control) {
        for (int i = 0; i < TOUCH_CONTROLS.length; i++)
            if (TOUCH_CONTROLS[i].equals(control))
                return TOUCH_DEFAULTS[i];
        return "CROSS";
    }

    public static String defaultPadTarget(String key) {
        for (int i = 0; i < PAD_KEYS.length; i++)
            if (PAD_KEYS[i].equals(key))
                return PAD_DEFAULTS[i];
        return NONE;
    }

    public static String touchTarget(SharedPreferences prefs, String control) {
        String value = prefs.getString(prefKeyTouch(control), null);
        return isTarget(value) ? value : defaultTouchTarget(control);
    }

    public static String padTarget(SharedPreferences prefs, String key) {
        String value = prefs.getString(prefKeyPad(key), null);
        return isTarget(value) ? value : defaultPadTarget(key);
    }

    public static List<String> extraPadKeys(SharedPreferences prefs) {
        List<String> out = new ArrayList<>();
        String raw = prefs.getString(KEY_PAD_EXTRA_KEYS, "");
        if (raw == null || raw.isEmpty())
            return out;
        String[] parts = raw.split(",");
        for (String p : parts) {
            String k = p.trim();
            if (!k.isEmpty() && !isBuiltInPadKey(k) && !out.contains(k))
                out.add(k);
        }
        return out;
    }

    public static List<String> allPadKeys(SharedPreferences prefs) {
        List<String> out = new ArrayList<>(PAD_KEYS.length + 8);
        for (String k : PAD_KEYS)
            out.add(k);
        out.addAll(extraPadKeys(prefs));
        return out;
    }

    private static void registerExtraPadKey(SharedPreferences prefs, SharedPreferences.Editor ed, String key) {
        if (key == null || key.isEmpty() || isBuiltInPadKey(key))
            return;
        Set<String> set = new LinkedHashSet<>(extraPadKeys(prefs));
        if (set.add(key)) {
            StringBuilder sb = new StringBuilder();
            for (String s : set) {
                if (sb.length() > 0)
                    sb.append(',');
                sb.append(s);
            }
            ed.putString(KEY_PAD_EXTRA_KEYS, sb.toString());
        }
    }

    public static boolean isTarget(String value) {
        if (value == null)
            return false;
        for (String target : TARGETS)
            if (target.equals(value))
                return true;
        return false;
    }

    public static String targetLabel(String target) {
        for (int i = 0; i < TARGETS.length; i++)
            if (TARGETS[i].equals(target))
                return TARGET_LABELS[i];
        return target;
    }

    public static String targetGameLabel(String target) {
        for (int i = 0; i < TARGETS.length; i++)
            if (TARGETS[i].equals(target))
                return TARGET_GAME_LABELS[i];
        return target;
    }

    public static String nextTarget(String current) {
        for (int i = 0; i < TARGETS.length; i++)
            if (TARGETS[i].equals(current))
                return TARGETS[(i + 1) % TARGETS.length];
        return TARGETS[0];
    }

    public static boolean isTrigger(String target) {
        return LEFT_TRIGGER.equals(target) || RIGHT_TRIGGER.equals(target);
    }

    public static boolean isSmartDodge(String target) {
        return DODGE_SMART.equals(target);
    }

    public static boolean isNone(String target) {
        return target == null || NONE.equals(target);
    }

    // ---- Connected controller detection & Auto-Map presets ---------------

    private static boolean hasAnyKey(InputDevice dev, int... keyCodes) {
        try {
            boolean[] res = dev.hasKeys(keyCodes);
            if (res == null)
                return false;
            for (boolean b : res)
                if (b)
                    return true;
        } catch (Throwable ignored) {
        }
        return false;
    }

    public static boolean isPhysicalControllerDevice(InputDevice dev) {
        if (dev == null || dev.isVirtual())
            return false;
        int src = dev.getSources();
        boolean isPad = (src & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD;
        boolean isJoy = (src & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
        if (!isPad && !isJoy)
            return false;
        if (isPad)
            return true;
        boolean hasStick = dev.getMotionRange(MotionEvent.AXIS_X) != null
                && dev.getMotionRange(MotionEvent.AXIS_Y) != null;
        boolean hasButtons = hasAnyKey(dev,
                KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_B,
                KeyEvent.KEYCODE_BUTTON_1, KeyEvent.KEYCODE_BUTTON_2,
                KeyEvent.KEYCODE_BUTTON_START, KeyEvent.KEYCODE_BUTTON_L1);
        return hasStick || hasButtons;
    }

    public static DetectedController classifyDevice(InputDevice dev) {
        if (!isPhysicalControllerDevice(dev))
            return null;
        String rawName = dev.getName();
        String name = (rawName != null && !rawName.trim().isEmpty())
                ? rawName.trim().replaceAll("\\s+", " ")
                : "USB / Bluetooth Controller";
        String low = name.toLowerCase(Locale.US);
        int vid = dev.getVendorId();
        int pid = dev.getProductId();
        int src = dev.getSources();
        boolean hasStd = hasAnyKey(dev,
                KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_B,
                KeyEvent.KEYCODE_BUTTON_X, KeyEvent.KEYCODE_BUTTON_Y);
        boolean hasGen = hasAnyKey(dev,
                KeyEvent.KEYCODE_BUTTON_1, KeyEvent.KEYCODE_BUTTON_2,
                KeyEvent.KEYCODE_BUTTON_3, KeyEvent.KEYCODE_BUTTON_4);
        boolean hasGamepadBit = (src & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD;

        if (vid == 0x057e || low.contains("nintendo") || low.contains("joy-con")
                || low.contains("pro controller") || low.contains("switch")) {
            return new DetectedController(dev.getId(), name, PRESET_SWITCH,
                    "Nintendo Switch", false, vid, pid);
        }
        if (vid == 0x054c || low.contains("sony") || low.contains("dualshock")
                || low.contains("dualsense") || low.contains("wireless controller")) {
            return new DetectedController(dev.getId(), name, PRESET_STANDARD,
                    "PlayStation", false, vid, pid);
        }
        if (vid == 0x045e || low.contains("xbox") || low.contains("x-box")
                || low.contains("xinput")) {
            return new DetectedController(dev.getId(), name, PRESET_STANDARD,
                    "Xbox / XInput", false, vid, pid);
        }
        if (!hasStd && (vid == 0x0810 || low.contains("twin usb")
                || low.contains("ps2") || low.contains("playsta"))) {
            return new DetectedController(dev.getId(), name, PRESET_GENERIC_PS2_ALT,
                    "Generic PS2 Adapter", true, vid, pid);
        }
        if (!hasStd && (vid == 0x046d || low.contains("dual action")
                || low.contains("rumblepad") || low.contains("f310"))) {
            return new DetectedController(dev.getId(), name, PRESET_GENERIC_DINPUT,
                    "Generic DirectInput", true, vid, pid);
        }
        if (!hasStd && (hasGen || !hasGamepadBit || vid == 0x0079
                || low.contains("microntek") || low.contains("dragonrise")
                || low.contains("usb joystick") || low.contains("usb gamepad")
                || low.contains("generic") || low.contains("shanwan"))) {
            return new DetectedController(dev.getId(), name, PRESET_GENERIC_PS,
                    "Generic USB (PS-Style)", true, vid, pid);
        }
        if (hasStd) {
            return new DetectedController(dev.getId(), name, PRESET_STANDARD,
                    "Standard Gamepad", false, vid, pid);
        }
        if (hasGen) {
            return new DetectedController(dev.getId(), name, PRESET_GENERIC_PS,
                    "Generic USB Controller", true, vid, pid);
        }
        return new DetectedController(dev.getId(), name, PRESET_STANDARD,
                "Controller", false, vid, pid);
    }

    public static DetectedController detectController(int preferredDeviceId) {
        try {
            if (preferredDeviceId >= 0) {
                InputDevice pref = InputDevice.getDevice(preferredDeviceId);
                DetectedController d = classifyDevice(pref);
                if (d != null)
                    return d;
            }
            int[] ids = InputDevice.getDeviceIds();
            if (ids != null) {
                for (int id : ids) {
                    InputDevice dev = InputDevice.getDevice(id);
                    DetectedController d = classifyDevice(dev);
                    if (d != null)
                        return d;
                }
            }
        } catch (Throwable ignored) {
        }
        return null;
    }

    public static String applyPreset(SharedPreferences prefs, String preset) {
        SharedPreferences.Editor ed = prefs.edit();
        for (String k : allPadKeys(prefs))
            ed.remove(prefKeyPad(k));
        ed.remove(KEY_PAD_EXTRA_KEYS);
        ed.putString(KEY_PAD_PROFILE, preset);

        if (PRESET_SWITCH.equals(preset)) {
            // Positional PS2 layout on Switch controllers (South=Cross, East=Circle,
            // West=Square, North=Triangle).
            ed.putString(prefKeyPad("B"), "CROSS");
            ed.putString(prefKeyPad("A"), "CIRCLE");
            ed.putString(prefKeyPad("Y"), "SQUARE");
            ed.putString(prefKeyPad("X"), "TRIANGLE");
        } else if (PRESET_GENERIC_PS.equals(preset)) {
            ed.putString(prefKeyPad("BTN_1"), "TRIANGLE");
            ed.putString(prefKeyPad("BTN_2"), "CIRCLE");
            ed.putString(prefKeyPad("BTN_3"), "CROSS");
            ed.putString(prefKeyPad("BTN_4"), "SQUARE");
            ed.putString(prefKeyPad("BTN_5"), "L1");
            ed.putString(prefKeyPad("BTN_6"), "R1");
            ed.putString(prefKeyPad("BTN_7"), "L2");
            ed.putString(prefKeyPad("BTN_8"), "R2");
            ed.putString(prefKeyPad("BTN_9"), "SELECT");
            ed.putString(prefKeyPad("BTN_10"), "START");
            ed.putString(prefKeyPad("BTN_11"), "L3");
            ed.putString(prefKeyPad("BTN_12"), "R3");
        } else if (PRESET_GENERIC_PS2_ALT.equals(preset)) {
            ed.putString(prefKeyPad("BTN_1"), "TRIANGLE");
            ed.putString(prefKeyPad("BTN_2"), "CIRCLE");
            ed.putString(prefKeyPad("BTN_3"), "CROSS");
            ed.putString(prefKeyPad("BTN_4"), "SQUARE");
            ed.putString(prefKeyPad("BTN_5"), "L2");
            ed.putString(prefKeyPad("BTN_6"), "R2");
            ed.putString(prefKeyPad("BTN_7"), "L1");
            ed.putString(prefKeyPad("BTN_8"), "R1");
            ed.putString(prefKeyPad("BTN_9"), "SELECT");
            ed.putString(prefKeyPad("BTN_10"), "START");
            ed.putString(prefKeyPad("BTN_11"), "L3");
            ed.putString(prefKeyPad("BTN_12"), "R3");
        } else if (PRESET_GENERIC_DINPUT.equals(preset)) {
            ed.putString(prefKeyPad("BTN_1"), "SQUARE");
            ed.putString(prefKeyPad("BTN_2"), "CROSS");
            ed.putString(prefKeyPad("BTN_3"), "CIRCLE");
            ed.putString(prefKeyPad("BTN_4"), "TRIANGLE");
            ed.putString(prefKeyPad("BTN_5"), "L1");
            ed.putString(prefKeyPad("BTN_6"), "R1");
            ed.putString(prefKeyPad("BTN_7"), "L2");
            ed.putString(prefKeyPad("BTN_8"), "R2");
            ed.putString(prefKeyPad("BTN_9"), "SELECT");
            ed.putString(prefKeyPad("BTN_10"), "START");
            ed.putString(prefKeyPad("BTN_11"), "L3");
            ed.putString(prefKeyPad("BTN_12"), "R3");
        }
        // PRESET_STANDARD uses the clean built-in defaults (both standard & generic
        // defaults remain active out-of-the-box).
        ed.apply();
        return presetLabel(preset);
    }

    // Describes which physical gamepad button(s) currently trigger a given PS2 target.
    public static String padSummaryForTarget(SharedPreferences prefs, String target) {
        return padSummaryForTarget(prefs, target,
                isGenericPreset(prefs.getString(KEY_PAD_PROFILE, "")));
    }

    public static String padSummaryForTarget(SharedPreferences prefs, String target, boolean preferGeneric) {
        List<String> keys = new ArrayList<>();
        List<String> extraExplicit = new ArrayList<>();
        List<String> allKeys = allPadKeys(prefs);
        for (String k : allKeys) {
            if (!target.equals(padTarget(prefs, k)))
                continue;
            if (isDpadKey(k)) {
                keys.add(padKeyLabel(k));
            } else if (preferGeneric) {
                if (isGenericPadKey(k)) {
                    keys.add(padKeyLabel(k));
                } else if (prefs.contains(prefKeyPad(k))) {
                    extraExplicit.add(padKeyLabel(k));
                }
            } else {
                if (isStandardPadKey(k)) {
                    keys.add(padKeyLabel(k));
                } else if (!isBuiltInPadKey(k)) {
                    // Always show dynamically captured SCAN_* / KEY_* bindings.
                    keys.add(padKeyLabel(k));
                } else if (prefs.contains(prefKeyPad(k))) {
                    extraExplicit.add(padKeyLabel(k));
                }
            }
        }
        if (keys.isEmpty())
            keys.addAll(extraExplicit);
        if (keys.isEmpty())
            return "Unbound";
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < keys.size(); i++) {
            if (i > 0)
                sb.append(" / ");
            sb.append(keys.get(i));
        }
        return sb.toString();
    }

    // Assigns physical button `physKey` -> `target`. Only swaps/replaces within the
    // matching key family (standard vs generic) so customising a Generic USB
    // controller does not disturb Xbox/PlayStation defaults (and vice versa).
    public static String bindPadKeyToTarget(SharedPreferences prefs, String physKey, String target) {
        String prevTargetOfKey = padTarget(prefs, physKey);
        if (target.equals(prevTargetOfKey) && prefs.contains(prefKeyPad(physKey)))
            return null;

        boolean keyIsGeneric = isGenericPadKey(physKey);
        boolean keyIsStandard = isStandardPadKey(physKey);
        boolean keyIsDpad = isDpadKey(physKey);

        List<String> prevKeysOfTarget = new ArrayList<>();
        for (String k : allPadKeys(prefs)) {
            if (k.equals(physKey) || !target.equals(padTarget(prefs, k)))
                continue;
            boolean sameFamily = (keyIsGeneric && isGenericPadKey(k))
                    || (keyIsStandard && isStandardPadKey(k))
                    || (keyIsDpad && isDpadKey(k))
                    || (isDpadKey(k) && !keyIsDpad && target.startsWith("DPAD_"));
            if (sameFamily)
                prevKeysOfTarget.add(k);
        }

        SharedPreferences.Editor ed = prefs.edit();
        registerExtraPadKey(prefs, ed, physKey);
        ed.putString(prefKeyPad(physKey), target);
        if (keyIsGeneric && prefs.getString(KEY_PAD_PROFILE, "").isEmpty()) {
            ed.putString(KEY_PAD_PROFILE, PRESET_GENERIC_PS);
        }
        String note = null;
        if (prevKeysOfTarget.size() == 1 && !isNone(prevTargetOfKey)) {
            String otherKey = prevKeysOfTarget.get(0);
            ed.putString(prefKeyPad(otherKey), prevTargetOfKey);
            note = "Swapped " + padKeyLabel(physKey) + " \u2194 " + padKeyLabel(otherKey);
        } else {
            for (String oldKey : prevKeysOfTarget) {
                ed.putString(prefKeyPad(oldKey), NONE);
            }
            if (!isNone(prevTargetOfKey) && !target.equals(prevTargetOfKey)) {
                note = padKeyLabel(physKey) + " moved from " + targetLabel(prevTargetOfKey);
            }
        }
        ed.apply();
        return note;
    }

    public static void clearPadTarget(SharedPreferences prefs, String target) {
        SharedPreferences.Editor ed = prefs.edit();
        for (String k : allPadKeys(prefs)) {
            if (target.equals(padTarget(prefs, k)))
                ed.putString(prefKeyPad(k), NONE);
        }
        ed.apply();
    }

    public static void resetPadDefaults(SharedPreferences prefs) {
        SharedPreferences.Editor ed = prefs.edit();
        for (String k : allPadKeys(prefs))
            ed.remove(prefKeyPad(k));
        ed.remove(KEY_PAD_EXTRA_KEYS);
        ed.remove(KEY_PAD_PROFILE);
        ed.remove(InputBindings.KEY_PAD_DEADZONE);
        ed.remove(InputBindings.KEY_PAD_SWAP_STICKS);
        ed.remove(InputBindings.KEY_PAD_SPRINT_ASSIST);
        ed.apply();
    }

    // The TouchPad bit for a target, or -1 for triggers, special actions, and unknowns.
    public static int targetBit(String target) {
        if (target == null)
            return -1;
        switch (target) {
            case "CROSS":
                return TouchPad.CROSS;
            case "CIRCLE":
                return TouchPad.CIRCLE;
            case "SQUARE":
                return TouchPad.SQUARE;
            case "TRIANGLE":
                return TouchPad.TRIANGLE;
            case "SELECT":
                return TouchPad.SELECT;
            case "START":
                return TouchPad.START;
            case "L3":
                return TouchPad.L3;
            case "R3":
                return TouchPad.R3;
            case "L1":
                return TouchPad.L1;
            case "R1":
                return TouchPad.R1;
            case "DPAD_UP":
                return TouchPad.DPAD_UP;
            case "DPAD_DOWN":
                return TouchPad.DPAD_DOWN;
            case "DPAD_LEFT":
                return TouchPad.DPAD_LEFT;
            case "DPAD_RIGHT":
                return TouchPad.DPAD_RIGHT;
            default:
                return -1;
        }
    }
}
