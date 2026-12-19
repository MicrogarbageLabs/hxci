//! A plain cargo test file, no hxtests: hxci runs it with kind = "libtest".

#[test]
fn adds() {
    assert_eq!(1 + 1, 2);
}

mod nested {
    #[test]
    fn works() {
        assert!(true);
    }

    #[test]
    fn fails() {
        assert_eq!(1, 2, "one is not two");
    }
}

#[test]
#[ignore]
fn ignored() {
    panic!("ignored tests do not run");
}

#[test]
#[should_panic(expected = "on purpose")]
fn should_panic() {
    panic!("on purpose");
}
