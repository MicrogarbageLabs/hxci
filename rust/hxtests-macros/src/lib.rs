//! The `#[hxtest]` attribute of the `hxtests` crate. Use it through
//! `hxtests::hxtest`; this crate has no other public items.
//!
//! It is written against `proc_macro` alone (no `syn` or `quote`), so the
//! harness pulls in no dependencies.

use proc_macro::{Delimiter, Spacing, TokenStream, TokenTree};

/// Marks a function as an hxtests test and registers it before `main`.
///
/// ```ignore
/// #[hxtest]
/// fn net_init() { /* ... */ }
///
/// #[hxtest(deps = ["net_init", "cfixtures/setup"], timeout_ms = 5000,
///          slots = 2, lock = "port_8080", outputs,
///          inputs = ["tests/data/*.bin"], suite = "net", retries = 1)]
/// fn net_roundtrip() { /* ... */ }
/// ```
///
/// The function takes no arguments and returns `()`.
#[proc_macro_attribute]
pub fn hxtest(attr: TokenStream, item: TokenStream) -> TokenStream {
    let options = match parse_options(attr) {
        Ok(options) => options,
        Err(message) => return error(&message, item),
    };
    let name = match function_name(&item) {
        Ok(name) => name,
        Err(message) => return error(&message, item),
    };
    let mut out = item;
    out.extend(registration(&name, &options).parse::<TokenStream>().unwrap());
    out
}

#[derive(Default)]
struct Options {
    /// Each value is Rust source text: literals are pasted through as
    /// written, so escapes and raw strings keep their meaning.
    deps: Vec<String>,
    inputs: Vec<String>,
    timeout_ms: Option<String>,
    slots: Option<String>,
    retries: Option<String>,
    lock: Option<String>,
    suite: Option<String>,
    outputs: bool,
}

const KEYS: &str = "deps, timeout_ms, slots, lock, outputs, inputs, suite, retries";

fn error(message: &str, item: TokenStream) -> TokenStream {
    let mut out: TokenStream = format!("::core::compile_error!({:?});", message)
        .parse()
        .unwrap();
    out.extend(item);
    out
}

fn is_punct(tree: Option<&TokenTree>, c: char) -> bool {
    matches!(tree, Some(TokenTree::Punct(p)) if p.as_char() == c)
}

/// A string literal's source text, or an error naming the option.
fn string_literal(tree: Option<&TokenTree>, key: &str) -> Result<String, String> {
    match tree {
        Some(TokenTree::Literal(lit)) => {
            let text = lit.to_string();
            if text.starts_with('"') || text.starts_with("r\"") || text.starts_with("r#") {
                Ok(text)
            } else {
                Err(format!("#[hxtest]: {} takes a string", key))
            }
        }
        _ => Err(format!("#[hxtest]: {} takes a string", key)),
    }
}

/// `["a", "b"]` as a list of literal source texts.
fn string_list(tree: Option<&TokenTree>, key: &str) -> Result<Vec<String>, String> {
    let group = match tree {
        Some(TokenTree::Group(g)) if g.delimiter() == Delimiter::Bracket => g,
        _ => return Err(format!("#[hxtest]: {} takes a list: [\"a\", \"b\"]", key)),
    };
    let tokens: Vec<TokenTree> = group.stream().into_iter().collect();
    let mut values = Vec::new();
    let mut i = 0;
    while i < tokens.len() {
        values.push(string_literal(tokens.get(i), key)?);
        i += 1;
        if i < tokens.len() {
            if !is_punct(tokens.get(i), ',') {
                return Err(format!("#[hxtest]: {} entries are separated by commas", key));
            }
            i += 1;
        }
    }
    Ok(values)
}

fn integer_literal(tree: Option<&TokenTree>, key: &str) -> Result<String, String> {
    match tree {
        Some(TokenTree::Literal(lit)) => {
            let text = lit.to_string();
            if text.starts_with(|c: char| c.is_ascii_digit()) && !text.contains('.') {
                Ok(text)
            } else {
                Err(format!("#[hxtest]: {} takes a whole number", key))
            }
        }
        _ => Err(format!("#[hxtest]: {} takes a whole number", key)),
    }
}

fn parse_options(attr: TokenStream) -> Result<Options, String> {
    let tokens: Vec<TokenTree> = attr.into_iter().collect();
    let mut options = Options::default();
    let mut i = 0;
    while i < tokens.len() {
        let key = match &tokens[i] {
            TokenTree::Ident(ident) => ident.to_string(),
            _ => return Err(format!("#[hxtest]: expected an option ({})", KEYS)),
        };
        i += 1;
        let has_value = is_punct(tokens.get(i), '=');
        if has_value {
            if let Some(TokenTree::Punct(p)) = tokens.get(i) {
                if p.spacing() == Spacing::Joint {
                    return Err(format!("#[hxtest]: write {} = value", key));
                }
            }
            i += 1;
        }
        let value = tokens.get(i);
        if !has_value && key != "outputs" {
            return Err(format!("#[hxtest]: {} needs a value: {} = ...", key, key));
        }
        match key.as_str() {
            "deps" => options.deps = string_list(value, &key)?,
            "inputs" => options.inputs = string_list(value, &key)?,
            "timeout_ms" => options.timeout_ms = Some(integer_literal(value, &key)?),
            "slots" => options.slots = Some(integer_literal(value, &key)?),
            "retries" => options.retries = Some(integer_literal(value, &key)?),
            "lock" => options.lock = Some(string_literal(value, &key)?),
            "suite" => options.suite = Some(string_literal(value, &key)?),
            "outputs" => {
                options.outputs = if has_value {
                    match value {
                        Some(TokenTree::Ident(b)) if b.to_string() == "true" => true,
                        Some(TokenTree::Ident(b)) if b.to_string() == "false" => false,
                        _ => return Err("#[hxtest]: outputs takes true or false".into()),
                    }
                } else {
                    true
                };
            }
            _ => {
                return Err(format!(
                    "#[hxtest]: unknown option '{}' (options: {})",
                    key, KEYS
                ))
            }
        }
        if has_value {
            i += 1;
        }
        if i < tokens.len() {
            if !is_punct(tokens.get(i), ',') {
                return Err("#[hxtest]: options are separated by commas".into());
            }
            i += 1;
        }
    }
    Ok(options)
}

/// The function's name; it must be a plain `fn name()`.
fn function_name(item: &TokenStream) -> Result<String, String> {
    let tokens: Vec<TokenTree> = item.clone().into_iter().collect();
    let mut i = 0;
    while i < tokens.len() {
        if let TokenTree::Ident(ident) = &tokens[i] {
            let word = ident.to_string();
            if word == "async" {
                return Err("#[hxtest] functions cannot be async".into());
            }
            if word == "fn" {
                let name = match tokens.get(i + 1) {
                    Some(TokenTree::Ident(name)) => name.to_string(),
                    _ => return Err("#[hxtest] goes on a function".into()),
                };
                match tokens.get(i + 2) {
                    Some(TokenTree::Group(g)) if g.delimiter() == Delimiter::Parenthesis => {
                        if !g.stream().is_empty() {
                            return Err("#[hxtest] functions take no arguments".into());
                        }
                    }
                    _ => return Err("#[hxtest] functions cannot be generic".into()),
                }
                return Ok(name);
            }
        }
        i += 1;
    }
    Err("#[hxtest] goes on a function".into())
}

fn list(values: &[String]) -> String {
    format!("&[{}]", values.join(", "))
}

fn option(value: &Option<String>) -> String {
    match value {
        Some(text) => format!("::core::option::Option::Some({})", text),
        None => "::core::option::Option::None".into(),
    }
}

/// A static describing the test, and a pointer to a function that links it
/// into the registry, placed where the platform runs such pointers before
/// `main`.
fn registration(name: &str, o: &Options) -> String {
    let test_name = name.strip_prefix("r#").unwrap_or(name);
    format!(
        r#"
const _: () = {{
    static HXTESTS_NODE: ::hxtests::__private::Node =
        ::hxtests::__private::Node::new(::hxtests::__private::Test {{
            name: {test_name:?},
            func: {name},
            file: ::core::file!(),
            line: ::core::line!(),
            suite: {suite},
            deps: {deps},
            timeout_ms: {timeout},
            slots: {slots},
            lock: {lock},
            outputs: {outputs},
            inputs: {inputs},
            retries: {retries},
        }});

    extern "C" fn hxtests_register() {{
        ::hxtests::__private::register(&HXTESTS_NODE);
    }}

    #[used]
    #[cfg_attr(any(target_os = "linux", target_os = "android",
                   target_os = "freebsd", target_os = "netbsd",
                   target_os = "openbsd", target_os = "dragonfly",
                   target_os = "illumos", target_os = "solaris",
                   target_os = "haiku", target_os = "fuchsia"),
               unsafe(link_section = ".init_array"))]
    #[cfg_attr(target_os = "cygwin", unsafe(link_section = ".ctors"))]
    #[cfg_attr(windows, unsafe(link_section = ".CRT$XCU"))]
    #[cfg_attr(target_vendor = "apple",
               unsafe(link_section = "__DATA,__mod_init_func"))]
    static HXTESTS_CTOR: extern "C" fn() = hxtests_register;
}};
"#,
        test_name = test_name,
        name = name,
        suite = option(&o.suite),
        deps = list(&o.deps),
        timeout = match &o.timeout_ms {
            Some(t) => format!("({}) as u64", t),
            None => "0".into(),
        },
        slots = match &o.slots {
            Some(s) => format!("({}) as u32", s),
            None => "0".into(),
        },
        retries = match &o.retries {
            Some(r) => format!("({}) as u32", r),
            None => "0".into(),
        },
        lock = option(&o.lock),
        outputs = o.outputs,
        inputs = list(&o.inputs),
    )
}
