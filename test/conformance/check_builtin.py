#!/usr/bin/env python3
"""Offline built-in conformance suites for:
- JSON (RFC 8259 / JSONTestSuite categories)
- CBOR (RFC 8949 Appendix A test vectors + malformed inputs)
- XML 1.0 (W3C xmlconf well-formedness, namespaces, char refs, XXE rejection)
"""

import json
import math
import os
import subprocess
import sys
import tempfile


SANITIZER_MARKERS = (
    "AddressSanitizer",
    "LeakSanitizer",
    "UndefinedBehaviorSanitizer",
    "runtime error:",
)


def is_crash_or_sanitizer(rc, err):
    if rc < 0:
        return True
    if rc not in (0, 1):
        return True
    return any(m in err for m in SANITIZER_MARKERS)


def run_driver(driver, fmt, payload_bytes):
    with tempfile.NamedTemporaryFile(delete=False) as tf:
        tf.write(payload_bytes)
        path = tf.name
    try:
        p = subprocess.run(
            [driver, fmt, path], capture_output=True, text=True, timeout=10
        )
        return p.returncode, p.stdout.strip(), p.stderr.strip()
    except subprocess.TimeoutExpired:
        return 124, "", "timeout"
    finally:
        os.unlink(path)


def json_strict_equal(a, b):
    """Strict JSON equality (distinguishes bool from int/float)."""
    if isinstance(a, bool) or isinstance(b, bool):
        return type(a) is type(b) and a == b
    if isinstance(a, (int, float)) and isinstance(b, (int, float)):
        if math.isnan(a) and math.isnan(b):
            return True
        return a == b
    if type(a) is not type(b):
        return False
    if isinstance(a, list):
        return len(a) == len(b) and all(
            json_strict_equal(x, y) for x, y in zip(a, b)
        )
    if isinstance(a, dict):
        return a.keys() == b.keys() and all(
            json_strict_equal(a[k], b[k]) for k in a
        )
    return a == b


def check_json(driver):
    valid = [
        # Core structures (JSONTestSuite y_*)
        ("empty_obj", b"{}", {}),
        ("utf8_bom_allowed", b"\xef\xbb\xbf{}", {}),
        ("empty_arr", b"[]", []),
        ("ws_all", b" \t\r\n { \t\r\n \"a\" \t : \r\n [ 1 , 2 ] \n } \r\n ", {"a": [1, 2]}),
        ("empty_key", b'{"":0}', {"": 0}),
        ("nested_arrays", b"[[[[[]]]]]", [[[[[]]]]]),
        ("nested_objects", b'{"a":{"b":{"c":{}}}}', {"a": {"b": {"c": {}}}}),
        ("booleans_null", b"[true, false, null]", [True, False, None]),
        ("top_level_str", b'"hello"', "hello"),
        ("top_level_int", b"42", 42),
        ("top_level_neg", b"-0", 0),
        ("top_level_true", b"true", True),
        ("top_level_false", b"false", False),
        ("top_level_null", b"null", None),
        # Numbers
        ("num_zero", b"[0, -0]", [0, 0]),
        ("num_int64_bounds", b"[9223372036854775807, -9223372036854775808]",
         [9223372036854775807, -9223372036854775808]),
        ("num_floats", b"[0.0, -0.0, 3.14159, 1e10, 1E+10, -2.5E-3, 1.0e0]",
         [0.0, 0.0, 3.14159, 1e10, 1e10, -0.0025, 1.0]),
        ("num_tiny_subnormal", b"[1e-308, 1e-400]", [1e-308, 0.0]),
        # Strings, escapes, Unicode & surrogate pairs
        ("all_escapes", b'"\\"\\\\\\/\\b\\f\\n\\r\\t"', '"\\/\b\f\n\r\t'),
        ("unicode_bmp", b'"\\u0041\\u03B1\\u4E2D"', "A\u03b1\u4e2d"),
        ("unicode_lower_hex", b'"\\u00e9\\u00fc"', "\u00e9\u00fc"),
        ("surrogate_pair_emoji", b'"\\uD83D\\uDE00"', "\U0001f600"),
        ("surrogate_pair_gclef", b'"\\uD834\\uDD1E"', "\U0001d11e"),
        ("surrogate_pair_max", b'"\\uDBFF\\uDFFF"', "\U0010ffff"),
        ("raw_utf8_multibyte", '"caf\u00e9 \u2603 \U0001f680"'.encode("utf-8"),
         "caf\u00e9 \u2603 \U0001f680"),
        ("nested_mixed", b'{"a":[1,{"b":"c\\n\\t\\"\\\\"},true,null]}',
         {"a": [1, {"b": 'c\n\t"\\'}, True, None]}),
    ]
    invalid = [
        # Empty / whitespace / trailing garbage (JSONTestSuite n_*)
        ("empty", b""),
        ("only_ws", b"   \t\r\n  "),
        ("trailing_garbage_obj", b"{} []"),
        ("trailing_garbage_num", b"1 2"),
        ("trailing_comma_obj", b'{"a":1,}'),
        ("trailing_comma_arr", b"[1,2,]"),
        ("leading_comma_arr", b"[,1]"),
        ("double_comma_arr", b"[1,,2]"),
        ("colon_instead_of_comma", b"[1:2]"),
        ("comma_instead_of_colon", b'{"a",1}'),
        ("missing_value", b'{"a":}'),
        ("missing_key", b'{:1}'),
        ("unquoted_key", b"{a:1}"),
        ("single_quotes_obj", b"{'a':1}"),
        ("single_quotes_str", b"'abc'"),
        ("unterminated_str", b'"abc'),
        ("unterminated_arr", b"[1, 2"),
        ("unterminated_obj", b'{"a":1'),
        ("extra_close_arr", b"[]]"),
        ("extra_close_obj", b"{}}"),
        ("mismatched_brackets", b"[1, 2}"),
        # Comments
        ("js_line_comment", b"// comment\n{}"),
        ("js_block_comment", b"/* comment */{}"),
        # Numbers
        ("leading_zero", b"[01]"),
        ("neg_leading_zero", b"[-01]"),
        ("plus_sign", b"[+1]"),
        ("bare_minus", b"[-]"),
        ("dot_leading", b"[.5]"),
        ("dot_trailing", b"[5.]"),
        ("neg_dot_leading", b"[-.5]"),
        ("exp_no_digits", b"[1e]"),
        ("exp_sign_no_digits", b"[1e+]"),
        ("hex_number", b"[0x10]"),
        ("nan_literal", b"NaN"),
        ("infinity_literal", b"Infinity"),
        ("neg_infinity_literal", b"-Infinity"),
        ("huge_overflow", b"[1e99999]"),
        # Literals
        ("true_caps", b"True"),
        ("false_caps", b"FALSE"),
        ("null_caps", b"NULL"),
        ("undefined", b"undefined"),
        ("trunc_true", b"tru"),
        ("trunc_false", b"fals"),
        ("trunc_null", b"nul"),
        # Strings, control chars, escapes, surrogates, invalid UTF-8
        ("unescaped_nul", b'"a\x00b"'),
        ("unescaped_tab", b'"a\tb"'),
        ("unescaped_lf", b'"a\nb"'),
        ("unescaped_cr", b'"a\rb"'),
        ("unescaped_ctrl_1f", b'"a\x1fb"'),
        ("bad_escape_x", b'"\\x20"'),
        ("bad_escape_a", b'"\\a"'),
        ("bad_escape_single_quote", b'"\\\'"'),
        ("trunc_escape", b'"\\'),
        ("trunc_unicode_escape", b'"\\u004"'),
        ("bad_hex_unicode_escape", b'"\\u00GG"'),
        ("lone_high_surrogate", b'"\\uD800"'),
        ("lone_low_surrogate", b'"\\uDC00"'),
        ("reversed_surrogates", b'"\\uDC00\\uD800"'),
        ("high_surrogate_followed_by_bmp", b'"\\uD800\\u0041"'),
        ("invalid_utf8_ff", b'"\xff"'),
        ("invalid_utf8_overlong", b'"\xc0\xaf"'),
        ("invalid_utf8_trunc_3byte", b'"\xe2\x82"'),
        ("formfeed_ws", b"\x0c{}"),
    ]
    failed = 0
    for name, raw, want in valid:
        rc, out, err = run_driver(driver, "json", raw)
        if rc != 0 or not json_strict_equal(json.loads(out), want):
            print(f"[JSON   ] FAIL valid/{name}: rc={rc} out={out!r} want={want!r} err={err!r}")
            failed += 1
    for name, raw in invalid:
        rc, out, err = run_driver(driver, "json", raw)
        if is_crash_or_sanitizer(rc, err):
            print(f"[JSON   ] FAIL invalid/{name}: CRASH/SANITIZER rc={rc} err={err!r}")
            failed += 1
        elif rc == 0:
            print(f"[JSON   ] FAIL invalid/{name}: accepted as {out!r}")
            failed += 1
    total = len(valid) + len(invalid)
    print(f"[CONFORM] json: {total - failed}/{total} passed")
    return failed


def check_cbor(driver):
    # RFC 8949 Appendix A test vectors (hex -> expected JSON value)
    valid = [
        # Unsigned integers (major type 0)
        ("uint_0", "00", 0),
        ("uint_1", "01", 1),
        ("uint_10", "0a", 10),
        ("uint_23", "17", 23),
        ("uint_24", "1818", 24),
        ("uint_25", "1819", 25),
        ("uint_100", "1864", 100),
        ("uint_1000", "1903e8", 1000),
        ("uint_1000000", "1a000f4240", 1000000),
        ("uint_1000000000000", "1b000000e8d4a51000", 1000000000000),
        ("uint_int64_max", "1b7fffffffffffffff", 9223372036854775807),
        # Negative integers (major type 1)
        ("neg_1", "20", -1),
        ("neg_10", "29", -10),
        ("neg_24", "37", -24),
        ("neg_25", "3818", -25),
        ("neg_100", "3863", -100),
        ("neg_1000", "3903e7", -1000),
        ("neg_1000000", "3a000f423f", -1000000),
        ("neg_int64_min", "3b7fffffffffffffff", -9223372036854775808),
        # Simple values (major type 7)
        ("false", "f4", False),
        ("true", "f5", True),
        ("null", "f6", None),
        # IEEE 754 float16 / float32 / float64
        ("float16_0", "f90000", 0.0),
        ("float16_neg0", "f98000", 0.0),
        ("float16_1", "f93c00", 1.0),
        ("float16_1_5", "f93e00", 1.5),
        ("float16_65504", "f97bff", 65504.0),
        ("float16_min_subnormal", "f90001", 5.960464477539063e-08),
        ("float16_min_normal", "f90400", 6.103515625e-05),
        ("float16_neg4", "f9c400", -4.0),
        ("float16_inf_to_json_null", "f97c00", None),
        ("float16_neginf_to_json_null", "f9fc00", None),
        ("float16_nan_to_json_null", "f97e00", None),
        ("float32_100000", "fa47c35000", 100000.0),
        ("float32_max", "fa7f7fffff", 3.4028234663852886e+38),
        ("float64_1_1", "fb3ff199999999999a", 1.1),
        ("float64_1e300", "fb7e37e43c8800759c", 1e300),
        ("float64_neg4_1", "fbc010666666666666", -4.1),
        # Text strings (major type 3)
        ("empty_str", "60", ""),
        ("str_a", "6161", "a"),
        ("str_ietf", "6449455446", "IETF"),
        ("str_quote_bs", "62225c", '"\\'),
        ("str_utf8_2byte", "62c3bc", "\u00fc"),
        ("str_utf8_3byte", "63e6b0b4", "\u6c34"),
        ("str_utf8_4byte", "64f0908591", "\U00010151"),
        ("indef_str", "7f657374726561646d696e67ff", "streaming"),
        ("indef_str_empty", "7fff", ""),
        # Arrays (major type 4)
        ("empty_arr", "80", []),
        ("arr_123", "83010203", [1, 2, 3]),
        ("nested_arr", "8301820203820405", [1, [2, 3], [4, 5]]),
        ("arr_25", "98190102030405060708090a0b0c0d0e0f101112131415161718181819",
         list(range(1, 26))),
        ("indef_arr_empty", "9fff", []),
        ("indef_arr", "9f018202039f0405ffff", [1, [2, 3], [4, 5]]),
        ("indef_arr_in_def", "83018202039f0405ff", [1, [2, 3], [4, 5]]),
        # Maps (major type 5)
        ("empty_map", "a0", {}),
        ("map_ab", "a26161016162820203", {"a": 1, "b": [2, 3]}),
        ("map_in_arr", "826161a161626163", ["a", {"b": "c"}]),
        ("map_5keys", "a56161614161626142616361436164614461656145",
         {"a": "A", "b": "B", "c": "C", "d": "D", "e": "E"}),
        ("indef_map_empty", "bfff", {}),
        ("indef_map", "bf61610161629f0203ffff", {"a": 1, "b": [2, 3]}),
        ("indef_map_fun", "bf6346756ef563416d7421ff", {"Fun": True, "Amt": -2}),
        # Mixed types
        ("mixed_array", "85f4f5f6006161", [False, True, None, 0, "a"]),
    ]
    invalid = [
        # Empty / truncated
        ("empty", ""),
        ("trunc_uint8", "18"),
        ("trunc_uint16", "1903"),
        ("trunc_uint32", "1a000f42"),
        ("trunc_uint64", "1b000000e8d4a510"),
        ("trunc_neg16", "3903"),
        ("trunc_str", "644945"),
        ("trunc_arr", "830102"),
        ("trunc_map_key", "a1"),
        ("trunc_map_val", "a16161"),
        ("trunc_float16", "f93c"),
        ("trunc_float32", "fa47c350"),
        ("trunc_float64", "fb3ff1999999"),
        # Indefinite-length errors
        ("unterminated_indef_arr", "9f0102"),
        ("unterminated_indef_map", "bf616101"),
        ("unterminated_indef_map_odd", "bf6161ff"),
        ("unterminated_indef_str", "7f6161"),
        ("indef_str_wrong_chunk", "7f01ff"),
        ("stray_break", "ff"),
        ("indef_uint", "1f"),
        ("indef_neg", "3f"),
        # Reserved additional info (28, 29, 30)
        ("reserved_ai_28", "1c"),
        ("reserved_ai_29", "1d"),
        ("reserved_ai_30", "1e"),
        ("reserved_ai_map_28", "bc"),
        # Trailing garbage
        ("trailing_byte", "0000"),
        # Invalid UTF-8 in text string
        ("invalid_utf8_str", "61ff"),
        ("overlong_utf8_str", "62c0af"),
    ]
    failed = 0
    for name, hx, want in valid:
        rc, out, err = run_driver(driver, "cbor", bytes.fromhex(hx))
        if rc != 0:
            print(f"[CBOR   ] FAIL valid/{name}: rc={rc} err={err!r}")
            failed += 1
            continue
        got = json.loads(out)
        if not json_strict_equal(got, want):
            print(f"[CBOR   ] FAIL valid/{name}: got={got!r} want={want!r}")
            failed += 1
    for name, hx in invalid:
        rc, out, err = run_driver(driver, "cbor", bytes.fromhex(hx))
        if is_crash_or_sanitizer(rc, err):
            print(f"[CBOR   ] FAIL invalid/{name}: CRASH/SANITIZER rc={rc} err={err!r}")
            failed += 1
        elif rc == 0:
            print(f"[CBOR   ] FAIL invalid/{name}: accepted as {out!r}")
            failed += 1
    total = len(valid) + len(invalid)
    print(f"[CONFORM] cbor: {total - failed}/{total} passed")
    return failed


def check_xml(driver):
    # W3C XML 1.0 well-formedness, namespaces, character refs, security
    valid = [
        ("minimal_empty", b"<root/>"),
        ("minimal_pair", b"<root></root>"),
        ("ws_around_root", b"  \r\n\t <root/> \r\n "),
        ("xml_decl_basic", b'<?xml version="1.0"?><r/>'),
        ("xml_decl_encoding", b'<?xml version="1.0" encoding="UTF-8"?><r/>'),
        ("xml_decl_standalone", b'<?xml version="1.0" encoding="UTF-8" standalone="yes"?><r/>'),
        ("xml_decl_single_quotes", b"<?xml version='1.0' encoding='UTF-8'?><r/>"),
        ("attrs_both_quotes", b'<a x="1" y=\'2\' z="a\'b" w=\'a"b\'/>'),
        ("attrs_whitespace", b'<a   x = "1" \n\t y = \'2\' />'),
        ("predefined_entities", b"<r>&lt;&gt;&amp;&quot;&apos;</r>"),
        ("attr_entities", b'<r a="&lt;&gt;&amp;&quot;&apos;&#65;&#x42;"/>'),
        ("numeric_char_refs", b"<r>&#65;&#x42;&#x03B1;&#x1F600;&#9;&#10;&#13;</r>"),
        ("cdata_basic", b"<r><![CDATA[<not a tag> & raw ' \" ]]></r>"),
        ("cdata_empty", b"<r><![CDATA[]]></r>"),
        ("cdata_brackets", b"<r><![CDATA[a]b]]c]]]></r>"),
        ("comment_and_pi", b"<!-- before --><?target data?><r><!-- inside --><?pi?></r><!-- after -->"),
        ("comment_single_dash", b"<!-- a - b - c --><r/>"),
        ("namespaces_prefixed", b'<ns:root xmlns:ns="http://example.com"><ns:item ns:a="1">ok</ns:item></ns:root>'),
        ("namespaces_default", b'<root xmlns="http://example.com"><child/></root>'),
        ("deep_mixed_content", b"<r>text1<a><b>c</b></a>text2<d/></r>"),
        ("utf8_names_and_text", "<r\u00e9 a=\"\u2603\">\U0001f680</r\u00e9>".encode("utf-8")),
        ("crlf_normalization", b"<r>line1\r\nline2\rline3</r>"),
        ("name_chars_punct", b"<_a1.b-c:d _x.1-2='v'/>"),
    ]
    invalid = [
        # Empty / missing / multiple roots
        ("empty", b""),
        ("only_ws", b"   \n\t  "),
        ("only_comment", b"<!-- no root -->"),
        ("only_decl", b'<?xml version="1.0"?>'),
        ("two_roots", b"<a/><b/>"),
        ("text_before_root", b"hello<a/>"),
        ("text_after_root", b"<a/>hello"),
        # Tag structure & nesting
        ("unclosed_tag", b"<root><child></root>"),
        ("mismatched_tag", b"<a></b>"),
        ("case_mismatched_tag", b"<Root></root>"),
        ("unterminated_start_tag", b"<root"),
        ("unterminated_end_tag", b"<root></root"),
        ("stray_end_tag", b"</root>"),
        ("empty_tag_name", b"<>"),
        ("space_after_lt", b"< root/>"),
        ("bad_name_start_digit", b"<1abc/>"),
        ("bad_name_start_dash", b"<-abc/>"),
        ("bad_name_start_dot", b"<.abc/>"),
        ("slash_in_middle", b"<a/b/>"),
        # Attributes
        ("unquoted_attr", b"<r a=1/>"),
        ("unterminated_attr", b'<r a="1/>'),
        ("duplicate_attr", b'<r a="1" a="2"/>'),
        ("lt_in_attr", b'<r a="1<2"/>'),
        ("unescaped_amp_in_attr", b'<r a="1&2"/>'),
        ("missing_attr_eq", b'<r a "1"/>'),
        ("missing_space_between_attrs", b'<r a="1"b="2"/>'),
        # Entities & character references
        ("unescaped_amp_in_text", b"<r>a & b</r>"),
        ("unknown_entity", b"<r>&unknown;</r>"),
        ("unterminated_entity", b"<r>&amp</r>"),
        ("empty_char_ref", b"<r>&#;</r>"),
        ("empty_hex_char_ref", b"<r>&#x;</r>"),
        ("char_ref_nul", b"<r>&#0;</r>"),
        ("char_ref_ctrl_0b", b"<r>&#x0B;</r>"),
        ("char_ref_surrogate", b"<r>&#xD800;</r>"),
        ("char_ref_fffe", b"<r>&#xFFFE;</r>"),
        ("char_ref_out_of_range", b"<r>&#x110000;</r>"),
        # Comments, CDATA, PI, XML decl
        ("comment_double_dash", b"<!-- bad -- comment --><r/>"),
        ("comment_triple_dash_end", b"<!-- bad ---><r/>"),
        ("unterminated_comment", b"<!-- unclosed<r/>"),
        ("unterminated_cdata", b"<r><![CDATA[unclosed</r>"),
        ("cdata_end_in_text", b"<r>a ]]> b</r>"),
        ("cdata_outside_root", b"<![CDATA[hi]]><r/>"),
        ("unterminated_pi", b"<?pi unclosed<r/>"),
        ("xml_decl_not_at_start", b" <?xml version='1.0'?><r/>"),
        ("xml_decl_after_root", b"<r/><?xml version='1.0'?>"),
        # Security: DOCTYPE / XXE / Billion Laughs
        ("xxe_doctype", b'<!DOCTYPE foo [<!ENTITY xxe SYSTEM "file:///etc/passwd">]><r>&xxe;</r>'),
        ("billion_laughs", b'<!DOCTYPE lolz [<!ENTITY lol "lol">]><r>&lol;</r>'),
        ("simple_doctype", b"<!DOCTYPE root><root/>"),
        # Invalid UTF-8 & control characters
        ("invalid_utf8", b"<r>\xff</r>"),
        ("raw_nul", b"<r>\x00</r>"),
    ]
    import xml.parsers.expat as expat

    def parse_xml10(text):
        state = {"root_attrs": None, "text": []}
        p = expat.ParserCreate()
        def start(tag, attrs):
            if state["root_attrs"] is None:
                state["root_attrs"] = dict(attrs)
        def char_data(s):
            state["text"].append(s)
        p.StartElementHandler = start
        p.CharacterDataHandler = char_data
        p.Parse(text, True)
        return state["root_attrs"] or {}, "".join(state["text"])

    # Expected semantic checks on parsed canonical XML 1.0 output
    expected_text = {
        "predefined_entities": "<>&\"'",
        "numeric_char_refs": "AB\u03b1\U0001f600\t\n\r",
        "cdata_basic": "<not a tag> & raw ' \" ",
        "cdata_empty": "",
        "cdata_brackets": "a]b]]c]",
        "crlf_normalization": "line1\nline2\nline3",
        "utf8_names_and_text": "\U0001f680",
    }
    expected_attrs = {
        "attrs_both_quotes": {"x": "1", "y": "2", "z": "a'b", "w": 'a"b'},
        "attrs_whitespace": {"x": "1", "y": "2"},
        "attr_entities": {"a": "<>&\"'AB"},
        "name_chars_punct": {"_x.1-2": "v"},
    }

    failed = 0
    for name, raw in valid:
        rc, out, err = run_driver(driver, "xml", raw)
        if rc != 0 or not out:
            print(f"[XML    ] FAIL valid/{name}: rc={rc} err={err!r}")
            failed += 1
            continue
        # Output must itself be well-formed XML 1.0 and round-trip idempotently
        try:
            got_attrs, got_text = parse_xml10(out)
        except expat.ExpatError as exc:
            print(f"[XML    ] FAIL valid/{name}: serialized output invalid XML: {exc} out={out!r}")
            failed += 1
            continue
        rc2, out2, err2 = run_driver(driver, "xml", out.encode("utf-8"))
        if rc2 != 0 or out2 != out:
            print(f"[XML    ] FAIL valid/{name}: round-trip mismatch rc2={rc2} err2={err2!r}")
            failed += 1
            continue
        if name in expected_text and got_text != expected_text[name]:
            print(f"[XML    ] FAIL valid/{name}: text={got_text!r} want={expected_text[name]!r}")
            failed += 1
            continue
        if name in expected_attrs and got_attrs != expected_attrs[name]:
            print(f"[XML    ] FAIL valid/{name}: attrib={got_attrs!r} want={expected_attrs[name]!r}")
            failed += 1
            continue
    for name, raw in invalid:
        rc, out, err = run_driver(driver, "xml", raw)
        if is_crash_or_sanitizer(rc, err):
            print(f"[XML    ] FAIL invalid/{name}: CRASH/SANITIZER rc={rc} err={err!r}")
            failed += 1
        elif rc == 0:
            print(f"[XML    ] FAIL invalid/{name}: accepted as {out!r}")
            failed += 1
    total = len(valid) + len(invalid)
    print(f"[CONFORM] xml: {total - failed}/{total} passed")
    return failed


def main():
    if len(sys.argv) != 3:
        sys.stderr.write(f"usage: {sys.argv[0]} json|cbor|xml <driver>\n")
        return 2
    fmt, driver = sys.argv[1], sys.argv[2]
    checks = {"json": check_json, "cbor": check_cbor, "xml": check_xml}
    if fmt not in checks:
        sys.stderr.write(f"unknown builtin format {fmt}\n")
        return 2
    return 1 if checks[fmt](driver) else 0


if __name__ == "__main__":
    sys.exit(main())
