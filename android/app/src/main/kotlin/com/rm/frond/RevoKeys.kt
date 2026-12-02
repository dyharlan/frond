package com.rm.frond

import android.view.KeyEvent

// Characters to key presses on the Psion Revo's keyboard, UK or US (the Diamond Mako and the 618c). The core
// maps host keys to the Revo's KSCAN matrix by position (native/BuiltInKeyboardMapping.h revoHostKey: letters,
// digits, ' , . Space, Enter, Tab, Del, Esc, Shift, Ctrl, Alt as Fn, Menu and the arrows), so a character is
// typed as the Revo key with its legend, with Shift or Fn held, as the legends in DeviceControls' revoArt and
// EPOC's key maps (Ekdata UK, EkData2 US) give them.
object RevoKeys {
    private fun symbols(us: Boolean): Map<Char, PalmKeys.Key> = buildMap {
        val quote = KeyEvent.KEYCODE_APOSTROPHE
        (if (us) "!@#$%^&*()" else "!\"£$%^&*()").forEachIndexed { i, c -> put(c, PalmKeys.Key(digit(i), shift = true)) }
        (if (us) "_~\\/<>[]{}" else "_#\\~<>[]{}").forEachIndexed { i, c -> put(c, PalmKeys.Key(digit(i), fn = true)) }
        if (us) {
            put(':', PalmKeys.Key(quote))
            put('"', PalmKeys.Key(quote, shift = true))
            put(';', PalmKeys.Key(quote, fn = true))
            put('?', PalmKeys.Key(KeyEvent.KEYCODE_COMMA, shift = true))
            put('\'', PalmKeys.Key(KeyEvent.KEYCODE_PERIOD, shift = true))
            put('|', PalmKeys.Key(KeyEvent.KEYCODE_L, fn = true))
        } else {
            put('\'', PalmKeys.Key(quote))
            put('@', PalmKeys.Key(quote, shift = true))
            put(':', PalmKeys.Key(quote, fn = true))
            put('/', PalmKeys.Key(KeyEvent.KEYCODE_COMMA, shift = true))
            put('?', PalmKeys.Key(KeyEvent.KEYCODE_PERIOD, shift = true))
            put(';', PalmKeys.Key(KeyEvent.KEYCODE_L, fn = true))
        }
        put(',', PalmKeys.Key(KeyEvent.KEYCODE_COMMA))
        put('.', PalmKeys.Key(KeyEvent.KEYCODE_PERIOD))
        put('€', PalmKeys.Key(KeyEvent.KEYCODE_E, fn = true))
        put('×', PalmKeys.Key(KeyEvent.KEYCODE_Y, fn = true))
        put('÷', PalmKeys.Key(KeyEvent.KEYCODE_U, fn = true))
        put('+', PalmKeys.Key(KeyEvent.KEYCODE_I, fn = true))
        put('-', PalmKeys.Key(KeyEvent.KEYCODE_O, fn = true))
        put('=', PalmKeys.Key(KeyEvent.KEYCODE_P, fn = true))
        put(' ', PalmKeys.Key(KeyEvent.KEYCODE_SPACE))
        put('\u00a0', PalmKeys.Key(KeyEvent.KEYCODE_SPACE))
        put('\n', PalmKeys.Key(KeyEvent.KEYCODE_ENTER))
        put('\r', PalmKeys.Key(KeyEvent.KEYCODE_ENTER))
        put('\t', PalmKeys.Key(KeyEvent.KEYCODE_TAB))
        put('\b', PalmKeys.Key(KeyEvent.KEYCODE_DEL))
        // Soft keyboards' curly quotes and dashes.
        val apostrophe = getValue('\'')
        val doubleQuote = getValue('"')
        put('‘', apostrophe)
        put('’', apostrophe)
        put('“', doubleQuote)
        put('”', doubleQuote)
        put('–', PalmKeys.Key(KeyEvent.KEYCODE_O, fn = true))
    }
    private val uk = symbols(us = false)
    private val usKeys = symbols(us = true)

    // Digit key i of 1 2 3 4 5 6 7 8 9 0.
    private fun digit(i: Int) = if (i == 9) KeyEvent.KEYCODE_0 else KeyEvent.KEYCODE_1 + i

    // The key for a character, or null when the Revo has none. us picks the US keyboard.
    fun forChar(c: Char, us: Boolean = false): PalmKeys.Key? = when (c) {
        in 'a'..'z' -> PalmKeys.Key(KeyEvent.KEYCODE_A + (c - 'a'))
        in 'A'..'Z' -> PalmKeys.Key(KeyEvent.KEYCODE_A + (c - 'A'), shift = true)
        in '0'..'9' -> PalmKeys.Key(KeyEvent.KEYCODE_0 + (c - '0'))
        else -> (if (us) usKeys else uk)[c]
    }

    fun forText(text: CharSequence, us: Boolean = false): List<PalmKeys.Key> = text.mapNotNull { forChar(it, us) }

    // Whether a machine has the US keyboard: the 618c, and the Revo Plus set to the Diamond Mako.
    fun usKeyboard(device: Device, model: PsionModel): Boolean =
        device.id == "psion-revo-618c" || (device.id == MachineSettings.PSION_REVO_PLUS && model == PsionModel.MAKO)

    // Phone keys the core maps to Revo keys by position (revoHostKey); every other key with a character
    // is typed as that character.
    private val placed = setOf(
        KeyEvent.KEYCODE_ESCAPE, KeyEvent.KEYCODE_DEL, KeyEvent.KEYCODE_FORWARD_DEL, KeyEvent.KEYCODE_ENTER,
        KeyEvent.KEYCODE_NUMPAD_ENTER, KeyEvent.KEYCODE_TAB, KeyEvent.KEYCODE_SPACE, KeyEvent.KEYCODE_APOSTROPHE,
        KeyEvent.KEYCODE_COMMA, KeyEvent.KEYCODE_PERIOD, KeyEvent.KEYCODE_SHIFT_LEFT, KeyEvent.KEYCODE_SHIFT_RIGHT,
        KeyEvent.KEYCODE_CTRL_LEFT, KeyEvent.KEYCODE_CTRL_RIGHT, KeyEvent.KEYCODE_ALT_LEFT, KeyEvent.KEYCODE_ALT_RIGHT,
        KeyEvent.KEYCODE_MENU, KeyEvent.KEYCODE_F1, KeyEvent.KEYCODE_DPAD_UP, KeyEvent.KEYCODE_DPAD_DOWN,
        KeyEvent.KEYCODE_DPAD_LEFT, KeyEvent.KEYCODE_DPAD_RIGHT,
    ) + (KeyEvent.KEYCODE_A..KeyEvent.KEYCODE_Z) + (KeyEvent.KEYCODE_0..KeyEvent.KEYCODE_9)
    // On the US keyboard the Revo's ' , . key has : , . on it, Shift ? and ', so the phone's own ' , . keys
    // are typed by their character there.
    private val placedUs = placed - setOf(KeyEvent.KEYCODE_APOSTROPHE, KeyEvent.KEYCODE_COMMA, KeyEvent.KEYCODE_PERIOD)
    private const val COMMAND = KeyEvent.META_CTRL_ON or KeyEvent.META_META_ON

    // A phone keyboard key the core has no Revo key for, typed as its character (char is the event's
    // unicodeChar, so Shift+= is +). Null for the keys the core maps itself, keys with no character,
    // Ctrl or Meta held, and characters the Revo can't type.
    fun hardwareKey(keyCode: Int, metaState: Int, char: Int, us: Boolean = false): PalmKeys.Key? =
        if (keyCode in (if (us) placedUs else placed) || metaState and COMMAND != 0 || char <= 0 || char > 0xffff) null else forChar(char.toChar(), us)

    // The phone's Shift and Alt keys held in metaState. They already reach the core as the Revo's Shift and
    // Fn, so they're let go around a character typed with hardwareKey.
    fun heldModifiers(metaState: Int): List<Int> = listOfNotNull(
        KeyEvent.KEYCODE_SHIFT_LEFT.takeIf { metaState and KeyEvent.META_SHIFT_LEFT_ON != 0 },
        KeyEvent.KEYCODE_SHIFT_RIGHT.takeIf { metaState and KeyEvent.META_SHIFT_RIGHT_ON != 0 },
        KeyEvent.KEYCODE_ALT_LEFT.takeIf { metaState and KeyEvent.META_ALT_LEFT_ON != 0 },
        KeyEvent.KEYCODE_ALT_RIGHT.takeIf { metaState and KeyEvent.META_ALT_RIGHT_ON != 0 },
    )
}
