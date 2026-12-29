//! Key names -> Snow "universal" scancodes (= Apple Extended Keyboard M0115 / ADB key codes).
//! Snow translates these to the M0110 code set for the Plus by itself.

pub const SHIFT: u8 = 0x38;

/// Scancode for a key name (case-insensitive). Single characters map to their unshifted key.
pub fn by_name(name: &str) -> Option<u8> {
    let n = name.to_ascii_lowercase();
    let sc = match n.as_str() {
        "return" | "enter" | "ret" => 0x24,
        "tab" => 0x30,
        "space" | "spc" => 0x31,
        "delete" | "backspace" | "bs" | "del" => 0x33,
        "esc" | "escape" => 0x35,
        "cmd" | "command" | "apple" => 0x37,
        "shift" => 0x38,
        "capslock" | "caps" => 0x39,
        "opt" | "option" | "alt" => 0x3A,
        "ctrl" | "control" => 0x36,
        "left" => 0x3B,
        "right" => 0x3C,
        "down" => 0x3D,
        "up" => 0x3E,
        _ => {
            let mut chars = n.chars();
            let c = chars.next()?;
            if chars.next().is_some() {
                return None;
            }
            return char_key(c).map(|(sc, _)| sc);
        }
    };
    Some(sc)
}

/// Scancode and "needs shift" for a printable ASCII character (US layout).
pub fn char_key(c: char) -> Option<(u8, bool)> {
    let lower = |c: char| -> Option<u8> {
        Some(match c {
            'a' => 0x00, 's' => 0x01, 'd' => 0x02, 'f' => 0x03, 'h' => 0x04, 'g' => 0x05,
            'z' => 0x06, 'x' => 0x07, 'c' => 0x08, 'v' => 0x09, 'b' => 0x0B, 'q' => 0x0C,
            'w' => 0x0D, 'e' => 0x0E, 'r' => 0x0F, 'y' => 0x10, 't' => 0x11, '1' => 0x12,
            '2' => 0x13, '3' => 0x14, '4' => 0x15, '6' => 0x16, '5' => 0x17, '=' => 0x18,
            '9' => 0x19, '7' => 0x1A, '-' => 0x1B, '8' => 0x1C, '0' => 0x1D, ']' => 0x1E,
            'o' => 0x1F, 'u' => 0x20, '[' => 0x21, 'i' => 0x22, 'p' => 0x23, 'l' => 0x25,
            'j' => 0x26, '\'' => 0x27, 'k' => 0x28, ';' => 0x29, '\\' => 0x2A, ',' => 0x2B,
            '/' => 0x2C, 'n' => 0x2D, 'm' => 0x2E, '.' => 0x2F, '`' => 0x32, ' ' => 0x31,
            '\n' | '\r' => 0x24, '\t' => 0x30,
            _ => return None,
        })
    };
    if let Some(sc) = lower(c) {
        return Some((sc, false));
    }
    if c.is_ascii_uppercase() {
        return lower(c.to_ascii_lowercase()).map(|sc| (sc, true));
    }
    let base = match c {
        '!' => '1', '@' => '2', '#' => '3', '$' => '4', '%' => '5', '^' => '6', '&' => '7',
        '*' => '8', '(' => '9', ')' => '0', '_' => '-', '+' => '=', '{' => '[', '}' => ']',
        '|' => '\\', ':' => ';', '"' => '\'', '<' => ',', '>' => '.', '?' => '/', '~' => '`',
        _ => return None,
    };
    lower(base).map(|sc| (sc, true))
}
