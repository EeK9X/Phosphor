//! Small text helpers the file formats share.

/// Lower case for A to Z only, so a file name compares the same on every PC, whatever its language.
pub fn lower(s: &str) -> String {
    s.to_ascii_lowercase()
}

/// Without spaces, tabs and line ends around it.
pub fn trim(s: &str) -> &str {
    s.trim_matches([' ', '\t', '\r', '\n'])
}

/// The file name of a path with either kind of slash.
pub fn file_name(path: &str) -> &str {
    path.rsplit(['\\', '/']).next().unwrap_or(path)
}

/// Text from a file: UTF-8 with or without its mark. Bytes that aren't UTF-8 become U+FFFD.
pub fn from_bytes(bytes: &[u8]) -> String {
    let bytes = bytes.strip_prefix(b"\xEF\xBB\xBF").unwrap_or(bytes);
    String::from_utf8_lossy(bytes).into_owned()
}

/// A plain whole number from 0, at most 10 digits (versions and counts in the preset library's files).
pub fn count(s: &str) -> Option<i64> {
    if s.is_empty() || s.len() > 10 || !s.bytes().all(|b| b.is_ascii_digit()) {
        return None;
    }
    s.parse().ok()
}

/// A number with this many decimals, halves away from zero, always with a point.
pub fn fixed(v: f32, digits: u32) -> String {
    let scale = 10i64.pow(digits);
    let n = (f64::from(v) * scale as f64).round() as i64;
    let (sign, n) = (if n < 0 { "-" } else { "" }, n.unsigned_abs());
    if digits == 0 {
        return format!("{sign}{n}");
    }
    let scale = scale.unsigned_abs();
    format!("{sign}{}.{:0width$}", n / scale, n % scale, width = digits as usize)
}

/// Like C's `%.9g`: nine significant digits, without trailing zeros, with an exponent only for very small or large
/// numbers.
pub fn general9(v: f64) -> String {
    if v == 0.0 {
        return if v.is_sign_negative() { "-0".into() } else { "0".into() };
    }
    let sci = format!("{v:.8e}");
    let Some((digits, exp)) = sci.split_once('e') else {
        return sci;
    };
    let exp: i32 = exp.parse().unwrap_or(0);
    let short = |s: &str| {
        if s.contains('.') { s.trim_end_matches('0').trim_end_matches('.').to_string() } else { s.to_string() }
    };
    if (-4..9).contains(&exp) {
        short(&format!("{v:.*}", (8 - exp) as usize))
    } else {
        format!("{}e{}{:02}", short(digits), if exp < 0 { '-' } else { '+' }, exp.abs())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn fixed_keeps_sign_and_zeros() {
        assert_eq!(fixed(-0.04, 2), "-0.04");
        assert_eq!(fixed(1.0, 2), "1.00");
        assert_eq!(fixed(0.0125, 3), "0.013");
        assert_eq!(fixed(-0.001, 2), "0.00");
    }

    #[test]
    fn general9_looks_like_printf() {
        for (v, want) in [
            (0.0, "0"),
            (1.0, "1"),
            (480.0, "480"),
            (0.1, "0.1"),
            (1.0 / 3.0, "0.333333333"),
            (0.00001234, "1.234e-05"),
            (123456789.0, "123456789"),
            (1234567890.0, "1.23456789e+09"),
            (-2.5, "-2.5"),
        ] {
            assert_eq!(general9(v), want);
        }
    }
}
