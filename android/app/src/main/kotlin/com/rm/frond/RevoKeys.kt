package com.rm.frond

import android.view.KeyEvent

// Characters to key presses on the Psion Revo's UK keyboard. The core maps host keys to the Revo's
// KSCAN matrix by position (native/BuiltInKeyboardMapping.h revoHostKey: letters, digits, ' , . Space,
// Enter, Tab, Del, Esc, Shift, Ctrl, Alt as Fn, Menu and the arrows), so a character is typed as the
// Revo key with its legend, with Shift or Fn held, as the legends in DeviceControls' revoArt give them.
object RevoKeys {
    private val shifted = "!\"£$%^&*()"
    private val fnDigits = "_#\\~<>[]{}"

    private val symbols: Map<Char, PalmKeys.Key> = buildMap {
        shifted.forEachIndexed { i, c -> put(c, PalmKeys.Key(digit(i), shift = true)) }
        fnDigits.forEachIndexed { i, c -> put(c, PalmKeys.Key(digit(i), fn = true)) }
        put('\'', PalmKeys.Key(KeyEvent.KEYCODE_APOSTROPHE))
        put('@', PalmKeys.Key(KeyEvent.KEYCODE_APOSTROPHE, shift = true))
        put(':', PalmKeys.Key(KeyEvent.KEYCODE_APOSTROPHE, fn = true))
        put(',', PalmKeys.Key(KeyEvent.KEYCODE_COMMA))
        put('/', PalmKeys.Key(KeyEvent.KEYCODE_COMMA, shift = true))
        put('.', PalmKeys.Key(KeyEvent.KEYCODE_PERIOD))
        put('?', PalmKeys.Key(KeyEvent.KEYCODE_PERIOD, shift = true))
        put('€', PalmKeys.Key(KeyEvent.KEYCODE_E, fn = true))
        put('×', PalmKeys.Key(KeyEvent.KEYCODE_Y, fn = true))
        put('÷', PalmKeys.Key(KeyEvent.KEYCODE_U, fn = true))
        put('+', PalmKeys.Key(KeyEvent.KEYCODE_I, fn = true))
        put('-', PalmKeys.Key(KeyEvent.KEYCODE_O, fn = true))
        put('=', PalmKeys.Key(KeyEvent.KEYCODE_P, fn = true))
        put(';', PalmKeys.Key(KeyEvent.KEYCODE_L, fn = true))
        put(' ', PalmKeys.Key(KeyEvent.KEYCODE_SPACE))
        put(' ', PalmKeys.Key(KeyEvent.KEYCODE_SPACE))
        put('\n', PalmKeys.Key(KeyEvent.KEYCODE_ENTER))
        put('\r', PalmKeys.Key(KeyEvent.KEYCODE_ENTER))
        put('\t', PalmKeys.Key(KeyEvent.KEYCODE_TAB))
        put('\b', PalmKeys.Key(KeyEvent.KEYCODE_DEL))
        // Soft keyboards' curly quotes and dashes.
        put('‘', PalmKeys.Key(KeyEvent.KEYCODE_APOSTROPHE))
        put('’', PalmKeys.Key(KeyEvent.KEYCODE_APOSTROPHE))
        put('“', PalmKeys.Key(KeyEvent.KEYCODE_2, shift = true))
        put('”', PalmKeys.Key(KeyEvent.KEYCODE_2, shift = true))
        put('–', PalmKeys.Key(KeyEvent.KEYCODE_O, fn = true))
    }

    // Digit key i of 1 2 3 4 5 6 7 8 9 0.
    private fun digit(i: Int) = if (i == 9) KeyEvent.KEYCODE_0 else KeyEvent.KEYCODE_1 + i

    // The key for a character, or null when the Revo has none.
    fun forChar(c: Char): PalmKeys.Key? = when (c) {
        in 'a'..'z' -> PalmKeys.Key(KeyEvent.KEYCODE_A + (c - 'a'))
        in 'A'..'Z' -> PalmKeys.Key(KeyEvent.KEYCODE_A + (c - 'A'), shift = true)
        in '0'..'9' -> PalmKeys.Key(KeyEvent.KEYCODE_0 + (c - '0'))
        else -> symbols[c]
    }

    fun forText(text: CharSequence): List<PalmKeys.Key> = text.mapNotNull { forChar(it) }

    // Phone keys with no place on the Revo's keyboard, which the core leaves out.
    private val unplaced = setOf(
        KeyEvent.KEYCODE_MINUS, KeyEvent.KEYCODE_EQUALS, KeyEvent.KEYCODE_SLASH, KeyEvent.KEYCODE_SEMICOLON,
        KeyEvent.KEYCODE_LEFT_BRACKET, KeyEvent.KEYCODE_RIGHT_BRACKET, KeyEvent.KEYCODE_BACKSLASH,
        KeyEvent.KEYCODE_NUMPAD_ADD, KeyEvent.KEYCODE_NUMPAD_SUBTRACT, KeyEvent.KEYCODE_NUMPAD_MULTIPLY,
        KeyEvent.KEYCODE_NUMPAD_DIVIDE, KeyEvent.KEYCODE_NUMPAD_EQUALS, KeyEvent.KEYCODE_NUMPAD_DOT,
        KeyEvent.KEYCODE_NUMPAD_COMMA,
    ) + (KeyEvent.KEYCODE_NUMPAD_0..KeyEvent.KEYCODE_NUMPAD_9)
    private const val HELD = KeyEvent.META_SHIFT_ON or KeyEvent.META_ALT_ON or KeyEvent.META_CTRL_ON or KeyEvent.META_META_ON

    // A phone keyboard key the core has no Revo key for, typed as its character instead: only with no
    // modifier held, so the Revo's Shift and Fn are free. Null for the keys the core maps itself.
    fun hardwareKey(keyCode: Int, metaState: Int, char: Int): PalmKeys.Key? =
        if (keyCode !in unplaced || metaState and HELD != 0 || char <= 0) null else forChar(char.toChar())
}
