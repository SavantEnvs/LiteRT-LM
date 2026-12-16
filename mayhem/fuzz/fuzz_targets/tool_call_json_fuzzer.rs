// Fuzzes json_parser::parse_json_expression (runtime/components/tool_use/rust/json_parser.rs), which
// parses the tool-call text a model emits. Its only caller, parsers.rs parse_json_expression (the cxx
// bridge the C++ tool-use code calls), takes the raw bytes and hands this function only valid UTF-8
// (decode_utf8), so a `&str` input (libFuzzer skips non-UTF-8 bytes) is the same contract.
#![no_main]
use libfuzzer_sys::fuzz_target;

fuzz_target!(|text: &str| {
    let _ = json_parser::parse_json_expression(text);
});
