CC     ?= gcc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Wpedantic
TARGET := foolish
SRCS   := main.c lexer.c parser.c codegen.c
OBJS   := $(SRCS:.c=.o)

HOSTED_EXAMPLES := \
	examples/hello.fooli \
	examples/fib.fooli \
	examples/v02_demo.fooli \
	examples/v03_demo.fooli \
	examples/v04_demo.fooli \
	examples/v05_demo.fooli \
	examples/v06_demo.fooli \
	examples/v07_demo.fooli \
	examples/v08_demo.fooli \
	examples/v09_demo.fooli

FS_PLAIN_MODULES := \
	examples/kernel_stub.fooli \
	examples/v05_kernel.fooli \
	examples/v06_kernel.fooli \
	examples/v08_kernel.fooli

FS_UEFI_MODULES := \
	examples/v09_uefi_stub.fooli \
	examples/os_hello/boot.fooli

FS_ELF_MODULES := \
	examples/os_hello/kernel.fooli

LIBC_SYM_RE := ^_?(printf|fprintf|sprintf|snprintf|vsnprintf|puts|putchar|fputs|fopen|fclose|fread|fwrite|malloc|calloc|realloc|free|memcpy|memmove|memset|memcmp|strlen|strcmp|strncmp|strcpy|strncpy|strcat|exit|abort|atoi|atof|strtol|strtod|strtoll|strtoull|qsort|rand|srand|getenv|system|time|clock|pthread_.*|__stack_chk_fail|__assert_fail|stderr|stdout|stdin)$$

SELFHOST_REGRESSIONS := \
	tests/selfhost_regressions/bug1_break_continue_try.fooli \
	tests/selfhost_regressions/bug2_defer_throw.fooli \
	tests/selfhost_regressions/bug3_try_volatile_local.fooli \
	tests/selfhost_regressions/bug4_raw_struct_method.fooli

NATIVE_TESTS := \
	tests/native/01_arith.fooli \
	tests/native/02_funcs_args.fooli \
	tests/native/03_loops_ctrl.fooli \
	tests/native/04_structs_ptrs.fooli \
	tests/native/05_arrays_globals.fooli \
	tests/native/06_defer.fooli \
	tests/native/07_regress.fooli \
	tests/native/08_safety.fooli \
	tests/native/09_v20b_features.fooli \
	tests/native/10_narrow_addr.fooli \
	tests/native/11_heap_collections.fooli \
	tests/native/12_defer_unwind.fooli \
	tests/native/13_generics_asm.fooli \
	tests/native/14_opt_correctness.fooli \
	tests/native/15_catch_null_oob.fooli

NATIVE_HOSTED := \
	examples/hello.fooli \
	examples/fib.fooli \
	$(NATIVE_TESTS)

.PHONY: all clean test test-asan selfhost test-selfhost test-native selfhost-native

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) $(OBJS) -o $(TARGET)

%.o: %.c foolish.h
	$(CC) $(CFLAGS) -c $< -o $@

test: $(TARGET)
	@set -e; \
	ROOT="$(CURDIR)"; \
	TMPD="$${TMPDIR:-/tmp}/foolish_test_$$$$"; \
	mkdir -p "$$TMPD"; \
	trap 'rm -rf "$$TMPD"' EXIT; \
	BIN="$$ROOT/$(TARGET)"; \
	if ! "$$BIN" --version >/dev/null 2>&1; then \
		BIN="$$TMPD/$(TARGET)"; \
		cp "$$ROOT/$(TARGET)" "$$BIN"; \
		chmod +x "$$BIN"; \
	fi; \
	echo "==> Version check"; \
	"$$BIN" --version; \
	echo "==> Hosted examples"; \
	for f in $(HOSTED_EXAMPLES); do \
		echo "  RUN $$f"; \
		(cd "$$TMPD" && "$$BIN" run "$$ROOT/$$f"); \
	done; \
	echo "  RUN examples/v08_project"; \
	(cd "$$ROOT/examples/v08_project" && "$$BIN" run); \
	echo "==> Unit tests (v10_test.fooli)"; \
	"$$BIN" test "$$ROOT/examples/v10_test.fooli"; \
	echo "==> Freestanding modules (.o + 0 libc symbols check)"; \
	check_nolibc() { \
		obj="$$1"; name="$$2"; \
		if command -v nm >/dev/null 2>&1; then \
			bad=$$(nm -u "$$obj" 2>/dev/null | awk '{print $$NF}' | grep -E '$(LIBC_SYM_RE)' || true); \
			if [ -n "$$bad" ]; then \
				echo "FAIL: libc symbol(s) in $$name:"; \
				echo "$$bad"; \
				exit 1; \
			fi; \
			undef=$$(nm -u "$$obj" 2>/dev/null | awk 'NF {print $$NF}' | tr '\n' ' '); \
			echo "  OK  $$name (undef: $${undef:-none})"; \
		else \
			echo "  OK  $$name (nm not found, skipped symbol check)"; \
		fi; \
	}; \
	for f in $(FS_PLAIN_MODULES); do \
		out="$$TMPD/$$(basename "$$f" .fooli).o"; \
		"$$BIN" build --freestanding -c "$$ROOT/$$f" -o "$$out"; \
		check_nolibc "$$out" "$$f"; \
	done; \
	for f in $(FS_UEFI_MODULES); do \
		out="$$TMPD/$$(echo "$$f" | tr '/' '_').o"; \
		"$$BIN" build --target uefi-x64 -c "$$ROOT/$$f" -o "$$out"; \
		check_nolibc "$$out" "$$f"; \
	done; \
	for f in $(FS_ELF_MODULES); do \
		out="$$TMPD/$$(echo "$$f" | tr '/' '_').o"; \
		"$$BIN" build --target elf-x64 -c "$$ROOT/$$f" -o "$$out"; \
		check_nolibc "$$out" "$$f"; \
	done; \
	echo "==> Checking examples/os_hello/"; \
	"$$BIN" check --target uefi-x64 "$$ROOT/examples/os_hello/boot.fooli"; \
	"$$BIN" check --target elf-x64 "$$ROOT/examples/os_hello/kernel.fooli"; \
	(cd "$$ROOT/examples/os_hello" && "$$BIN" check); \
	echo "==> Linking examples/os_hello/kernel.elf"; \
	kelf="$$TMPD/foolish_test_kernel.elf"; \
	if "$$BIN" build --target elf-x64 --linker-script "$$ROOT/examples/os_hello/kernel.ld" "$$ROOT/examples/os_hello/kernel.fooli" -o "$$kelf" >"$$TMPD/klink.log" 2>&1; then \
		if command -v readelf >/dev/null 2>&1; then \
			if readelf -l "$$kelf" | awk '$$1 == "INTERP" { found=1 } END { exit !found }'; then \
				echo "FAIL: kernel.elf contains an INTERP segment"; \
				readelf -l "$$kelf"; \
				exit 1; \
			fi; \
			echo "  OK  examples/os_hello/kernel.elf (linked, no INTERP segment)"; \
		else \
			echo "  OK  examples/os_hello/kernel.elf (linked; readelf not found, skipped INTERP check)"; \
		fi; \
	else \
		host_arch=$$(uname -m 2>/dev/null || echo unknown); \
		case "$$host_arch" in \
			x86_64|amd64) \
				echo "FAIL: could not link examples/os_hello/kernel.elf on $$host_arch:"; \
				cat "$$TMPD/klink.log"; \
				exit 1; \
				;; \
			*) \
				echo "  SKIP full x86_64 kernel.elf link on host $$host_arch (verifying --emit-c + -c)"; \
				cat "$$TMPD/klink.log"; \
				kc="$$TMPD/foolish_test_kernel.c"; \
				ko="$$TMPD/foolish_test_kernel.o"; \
				"$$BIN" build --freestanding --emit-c "$$ROOT/examples/os_hello/kernel.fooli" -o "$$kc"; \
				"$(CC)" -std=c99 -O2 -ffreestanding -c "$$kc" -o "$$ko"; \
				check_nolibc "$$ko" "examples/os_hello/kernel.fooli (host fallback -c)"; \
				echo "  OK  examples/os_hello/kernel.fooli (--emit-c + -c on $$host_arch)"; \
				;; \
		esac; \
	fi; \
	echo "==> make test: ALL PASSED"

test-asan: $(TARGET)
	@set -e; \
	ROOT="$(CURDIR)"; \
	TMPD="$${TMPDIR:-/tmp}/foolish_asan_$$$$"; \
	mkdir -p "$$TMPD"; \
	trap 'rm -rf "$$TMPD"' EXIT; \
	BIN="$$ROOT/$(TARGET)"; \
	if ! "$$BIN" --version >/dev/null 2>&1; then \
		BIN="$$TMPD/$(TARGET)"; \
		cp "$$ROOT/$(TARGET)" "$$BIN"; \
		chmod +x "$$BIN"; \
	fi; \
	printf '#include <stdio.h>\nint main(void) { return 0; }\n' > "$$TMPD/probe.c"; \
	if ! "$(CC)" -std=c99 -O2 -fsanitize=address,undefined "$$TMPD/probe.c" -o "$$TMPD/probe" >/dev/null 2>&1 || ! "$$TMPD/probe" >/dev/null 2>&1; then \
		echo "SKIP: -fsanitize=address,undefined is not supported by $(CC) on this host"; \
		exit 0; \
	fi; \
	export UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1"; \
	echo "==> ASan+UBSan: examples/v07_demo.fooli"; \
	"$$BIN" build --cc "$(CC)" --cflag -fsanitize=address,undefined "$$ROOT/examples/v07_demo.fooli" -o "$$TMPD/v07_demo"; \
	"$$TMPD/v07_demo"; \
	echo "==> ASan+UBSan: examples/v08_demo.fooli"; \
	"$$BIN" build --cc "$(CC)" --cflag -fsanitize=address,undefined "$$ROOT/examples/v08_demo.fooli" -o "$$TMPD/v08_demo"; \
	"$$TMPD/v08_demo"; \
	echo "==> ASan+UBSan: examples/v10_test.fooli"; \
	mkdir -p "$$TMPD/v10_asan"; \
	printf 'name = "v10_asan"\nentry = "%s/examples/v10_test.fooli"\ncc = "%s"\ncflags = ["-fsanitize=address,undefined"]\n' "$$ROOT" "$(CC)" > "$$TMPD/v10_asan/foolish.toml"; \
	(cd "$$TMPD/v10_asan" && "$$BIN" test); \
	echo "==> make test-asan: ALL PASSED"

selfhost: $(TARGET)
	@set -e; \
	ROOT="$(CURDIR)"; \
	TMPD="$${TMPDIR:-/tmp}/foolish_selfhost_$$$$"; \
	mkdir -p "$$TMPD" "$$ROOT/build"; \
	trap 'rm -rf "$$TMPD"' EXIT; \
	run_bin() { \
		src="$$1"; name="$$2"; \
		if "$$src" --version >/dev/null 2>&1; then \
			echo "$$src"; \
		else \
			dst="$$TMPD/$$name"; \
			cp "$$src" "$$dst"; \
			chmod +x "$$dst"; \
			echo "$$dst"; \
		fi; \
	}; \
	S0=$$(run_bin "$$ROOT/$(TARGET)" "foolish_s0"); \
	echo "==> Stage 0 -> build/foolish_s1"; \
	"$$S0" build "$$ROOT/selfhost/main.fooli" -o "$$ROOT/build/foolish_s1"; \
	S1=$$(run_bin "$$ROOT/build/foolish_s1" "foolish_s1"); \
	echo "==> Stage 1 -> build/stage1.c"; \
	"$$S1" build --emit-c "$$ROOT/selfhost/main.fooli" -o "$$ROOT/build/stage1.c"; \
	echo "==> Stage 1 -> build/foolish_s2"; \
	"$$S1" build "$$ROOT/selfhost/main.fooli" -o "$$ROOT/build/foolish_s2"; \
	S2=$$(run_bin "$$ROOT/build/foolish_s2" "foolish_s2"); \
	echo "==> Stage 2 -> build/stage2.c"; \
	"$$S2" build --emit-c "$$ROOT/selfhost/main.fooli" -o "$$ROOT/build/stage2.c"; \
	echo "==> Fixed-point verification"; \
	cmp "$$ROOT/build/stage1.c" "$$ROOT/build/stage2.c"; \
	echo "BOOTSTRAP OK: stage1.c == stage2.c (byte-for-byte identical)"

test-selfhost: selfhost
	@set -e; \
	ROOT="$(CURDIR)"; \
	TMPD="$${TMPDIR:-/tmp}/foolish_test_sh_$$$$"; \
	mkdir -p "$$TMPD"; \
	trap 'rm -rf "$$TMPD"' EXIT; \
	run_bin() { \
		src="$$1"; name="$$2"; \
		if "$$src" --version >/dev/null 2>&1; then \
			echo "$$src"; \
		else \
			dst="$$TMPD/$$name"; \
			cp "$$src" "$$dst"; \
			chmod +x "$$dst"; \
			echo "$$dst"; \
		fi; \
	}; \
	S0=$$(run_bin "$$ROOT/$(TARGET)" "foolish_s0"); \
	S2=$$(run_bin "$$ROOT/build/foolish_s2" "foolish_s2"); \
	echo "==> Selfhost version check"; \
	ver=$$("$$S2" --version); \
	echo "  $$ver"; \
	test "$$ver" = "Foolish 2.4.0"; \
	echo "==> Selfhost info check (color + --ascii, width <= 78)"; \
	"$$S2" info > "$$TMPD/info_color.txt"; \
	"$$S2" info --ascii > "$$TMPD/info_ascii.txt"; \
	python3 -c 'import re, sys; ansi = re.compile(r"\x1b\[[0-9;]*m"); empty = ""; esc = chr(27); \
[sys.exit("FAIL: line width " + str(len(ansi.sub(empty, ln))) + " > 78 in " + p) \
 for p in sys.argv[1:] for ln in open(p, encoding="utf-8").read().splitlines() \
 if len(ansi.sub(empty, ln)) > 78]; \
txt_a = open(sys.argv[2], encoding="utf-8").read(); \
assert esc not in txt_a, "ANSI escape in --ascii"; \
assert "Foolish 2.4.0" in txt_a, "missing version in --ascii"; \
print("  OK  info & info --ascii (clean width <= 78)")' "$$TMPD/info_color.txt" "$$TMPD/info_ascii.txt"; \
	echo "==> Parity diff: Stage 0 vs Stage 2 (hosted examples + regressions)"; \
	for f in $(HOSTED_EXAMPLES) $(SELFHOST_REGRESSIONS); do \
		set +e; \
		rm -rf "$$TMPD/v04_tmp_dir"; \
		(cd "$$TMPD" && "$$S0" run "$$ROOT/$$f") > "$$TMPD/s0.out" 2>"$$TMPD/s0.err"; rc0=$$?; \
		rm -rf "$$TMPD/v04_tmp_dir"; \
		(cd "$$TMPD" && "$$S2" run "$$ROOT/$$f") > "$$TMPD/s2.out" 2>"$$TMPD/s2.err"; rc2=$$?; \
		set -e; \
		if [ "$$rc0" != "$$rc2" ]; then \
			echo "FAIL: exit code mismatch on $$f (stage0=$$rc0 stage2=$$rc2)"; \
			cat "$$TMPD/s0.err"; cat "$$TMPD/s2.err"; \
			exit 1; \
		fi; \
		if ! diff -u "$$TMPD/s0.out" "$$TMPD/s2.out"; then \
			echo "FAIL: stdout mismatch on $$f"; \
			exit 1; \
		fi; \
		echo "  OK  $$f (rc=$$rc2)"; \
	done; \
	echo "  DIFF examples/v08_project (foolish.toml)"; \
	set +e; \
	(cd "$$ROOT/examples/v08_project" && "$$S0" run) > "$$TMPD/s0.out" 2>"$$TMPD/s0.err"; rc0=$$?; \
	(cd "$$ROOT/examples/v08_project" && "$$S2" run) > "$$TMPD/s2.out" 2>"$$TMPD/s2.err"; rc2=$$?; \
	set -e; \
	test "$$rc0" = "$$rc2"; \
	diff -u "$$TMPD/s0.out" "$$TMPD/s2.out"; \
	echo "  OK  examples/v08_project (rc=$$rc2)"; \
	echo "==> Selfhost v08_demo FTM zero-leak check"; \
	"$$S2" run "$$ROOT/examples/v08_demo.fooli" > "$$TMPD/v08.out"; \
	grep -q "live=0 bytes=0 zone=0" "$$TMPD/v08.out" || { echo "FAIL: v08_demo did not end with live=0 bytes=0 zone=0"; tail -n 10 "$$TMPD/v08.out"; exit 1; }; \
	echo "  OK  v08_demo (live=0 bytes=0 zone=0)"; \
	echo "==> Selfhost unit tests (examples/v10_test.fooli)"; \
	"$$S2" test "$$ROOT/examples/v10_test.fooli"; \
	echo "==> Selfhost ASan+UBSan check (v07_demo, v08_demo)"; \
	printf '#include <stdio.h>\nint main(void) { return 0; }\n' > "$$TMPD/probe.c"; \
	if "$(CC)" -std=c99 -O2 -fsanitize=address,undefined "$$TMPD/probe.c" -o "$$TMPD/probe" >/dev/null 2>&1 && "$$TMPD/probe" >/dev/null 2>&1; then \
		export UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1"; \
		"$$S2" build --cc "$(CC)" --cflag -fsanitize=address,undefined "$$ROOT/examples/v07_demo.fooli" -o "$$TMPD/s2_v07_asan"; \
		"$$TMPD/s2_v07_asan" > /dev/null; \
		echo "  OK  ASan+UBSan v07_demo"; \
		"$$S2" build --cc "$(CC)" --cflag -fsanitize=address,undefined "$$ROOT/examples/v08_demo.fooli" -o "$$TMPD/s2_v08_asan"; \
		"$$TMPD/s2_v08_asan" > "$$TMPD/s2_v08_asan.out"; \
		grep -q "live=0 bytes=0 zone=0" "$$TMPD/s2_v08_asan.out"; \
		echo "  OK  ASan+UBSan v08_demo (live=0 bytes=0 zone=0)"; \
	else \
		echo "  SKIP ASan+UBSan not supported by $(CC) on this host"; \
	fi; \
	echo "==> Selfhost freestanding modules (.o + 0 libc symbols check)"; \
	check_nolibc() { \
		obj="$$1"; name="$$2"; \
		if command -v nm >/dev/null 2>&1; then \
			bad=$$(nm -u "$$obj" 2>/dev/null | awk '{print $$NF}' | grep -E '$(LIBC_SYM_RE)' || true); \
			if [ -n "$$bad" ]; then \
				echo "FAIL: libc symbol(s) in $$name:"; \
				echo "$$bad"; \
				exit 1; \
			fi; \
			undef=$$(nm -u "$$obj" 2>/dev/null | awk 'NF {print $$NF}' | tr '\n' ' '); \
			echo "  OK  $$name (undef: $${undef:-none})"; \
		else \
			echo "  OK  $$name (nm not found, skipped symbol check)"; \
		fi; \
	}; \
	for f in $(FS_PLAIN_MODULES); do \
		out="$$TMPD/s2_$$(basename "$$f" .fooli).o"; \
		"$$S2" build --freestanding -c "$$ROOT/$$f" -o "$$out"; \
		check_nolibc "$$out" "$$f"; \
	done; \
	for f in $(FS_UEFI_MODULES); do \
		out="$$TMPD/s2_$$(echo "$$f" | tr '/' '_').o"; \
		"$$S2" build --target uefi-x64 -c "$$ROOT/$$f" -o "$$out"; \
		check_nolibc "$$out" "$$f"; \
	done; \
	for f in $(FS_ELF_MODULES); do \
		out="$$TMPD/s2_$$(echo "$$f" | tr '/' '_').o"; \
		"$$S2" build --target elf-x64 -c "$$ROOT/$$f" -o "$$out"; \
		check_nolibc "$$out" "$$f"; \
	done; \
	echo "==> Selfhost linking examples/os_hello/kernel.elf"; \
	kelf="$$TMPD/s2_kernel.elf"; \
	if "$$S2" build --target elf-x64 --linker-script "$$ROOT/examples/os_hello/kernel.ld" "$$ROOT/examples/os_hello/kernel.fooli" -o "$$kelf" >"$$TMPD/s2_klink.log" 2>&1; then \
		if command -v readelf >/dev/null 2>&1; then \
			if readelf -l "$$kelf" | awk '$$1 == "INTERP" { found=1 } END { exit !found }'; then \
				echo "FAIL: s2 kernel.elf contains an INTERP segment"; \
				exit 1; \
			fi; \
			echo "  OK  s2 kernel.elf (linked, no INTERP segment)"; \
		else \
			echo "  OK  s2 kernel.elf (linked; readelf not found)"; \
		fi; \
	else \
		host_arch=$$(uname -m 2>/dev/null || echo unknown); \
		case "$$host_arch" in \
			x86_64|amd64) \
				echo "FAIL: s2 could not link kernel.elf on $$host_arch:"; \
				cat "$$TMPD/s2_klink.log"; \
				exit 1; \
				;; \
			*) \
				echo "  SKIP full x86_64 kernel.elf link on host $$host_arch (verifying --emit-c + -c)"; \
				"$$S2" build --freestanding --emit-c "$$ROOT/examples/os_hello/kernel.fooli" -o "$$TMPD/s2_k.c"; \
				"$(CC)" -std=c99 -O2 -ffreestanding -c "$$TMPD/s2_k.c" -o "$$TMPD/s2_k.o"; \
				check_nolibc "$$TMPD/s2_k.o" "s2 kernel.fooli (host fallback -c)"; \
				;; \
		esac; \
	fi; \
	echo "==> Selfhost negative tests"; \
	set +e; \
	"$$S2" check "$$ROOT/tests/selfhost_regressions/bug5_dup_func_neg.fooli" >"$$TMPD/neg.out" 2>"$$TMPD/neg.err"; rc=$$?; \
	set -e; \
	test "$$rc" != 0; \
	grep -q "Duplicate function declaration 'f'" "$$TMPD/neg.err"; \
	grep -q '\^' "$$TMPD/neg.err"; \
	echo "  OK  negative: duplicate function declaration"; \
	printf 'x: int = "oops"\n' > "$$TMPD/neg_type.fooli"; \
	set +e; \
	"$$S2" check "$$TMPD/neg_type.fooli" >"$$TMPD/neg.out" 2>"$$TMPD/neg.err"; rc=$$?; \
	set -e; \
	test "$$rc" != 0; \
	grep -q '\^' "$$TMPD/neg.err"; \
	echo "  OK  negative: type mismatch with caret"; \
	printf 'fn f()\n    xs: int[] = [1, 2]\nend\n' > "$$TMPD/neg_fs.fooli"; \
	set +e; \
	"$$S2" check --freestanding "$$TMPD/neg_fs.fooli" >"$$TMPD/neg.out" 2>"$$TMPD/neg.err"; rc=$$?; \
	set -e; \
	test "$$rc" != 0; \
	grep -q "not available in freestanding mode" "$$TMPD/neg.err"; \
	echo "  OK  negative: hosted feature rejected in --freestanding"; \
	printf '@test\nfn fail_case()\n    assert false, "boom"\nend\n' > "$$TMPD/neg_test.fooli"; \
	set +e; \
	"$$S2" test "$$TMPD/neg_test.fooli" >"$$TMPD/neg.out" 2>"$$TMPD/neg.err"; rc=$$?; \
	set -e; \
	test "$$rc" != 0; \
	grep -q "FAIL fail_case" "$$TMPD/neg.out"; \
	echo "  OK  negative: failing @test exits nonzero"; \
	printf 'fn f()\n    unused_var = 42\nend\nf()\n' > "$$TMPD/neg_warn.fooli"; \
	set +e; \
	"$$S2" check --deny-warnings "$$TMPD/neg_warn.fooli" >"$$TMPD/neg.out" 2>"$$TMPD/neg.err"; rc=$$?; \
	set -e; \
	test "$$rc" != 0; \
	grep -q "Unused local variable 'unused_var'" "$$TMPD/neg.err"; \
	echo "  OK  negative: --deny-warnings exits nonzero"; \
	echo "==> make test-selfhost: ALL PASSED"

selfhost-native: selfhost
	@set -e; \
	ROOT="$(CURDIR)"; \
	TMPD="$${TMPDIR:-/tmp}/foolish_sh_nat_$$$$"; \
	mkdir -p "$$TMPD" "$$ROOT/build"; \
	trap 'rm -rf "$$TMPD"' EXIT; \
	run_bin() { \
		src="$$1"; name="$$2"; \
		if "$$src" --version >/dev/null 2>&1; then \
			echo "$$src"; \
		else \
			dst="$$TMPD/$$name"; \
			cp "$$src" "$$dst"; \
			chmod +x "$$dst"; \
			echo "$$dst"; \
		fi; \
	}; \
	S2=$$(run_bin "$$ROOT/build/foolish_s2" "foolish_s2"); \
	OBJD=""; \
	if command -v llvm-objdump >/dev/null 2>&1; then OBJD="llvm-objdump"; \
	elif command -v objdump >/dev/null 2>&1; then OBJD="objdump"; fi; \
	HOST_ARCH=$$(uname -m 2>/dev/null || echo unknown); \
	RUNNER=""; \
	case "$$HOST_ARCH" in \
		x86_64|amd64) RUNNER="direct" ;; \
		*) if command -v qemu-x86_64 >/dev/null 2>&1; then RUNNER="qemu-x86_64"; fi ;; \
	esac; \
	echo "==> [A] Native self-host: build/foolish_s2 build --native selfhost/main.fooli -> build/foolish_n1"; \
	"$$S2" build --native "$$ROOT/selfhost/main.fooli" -o "$$ROOT/build/foolish_n1"; \
	echo "==> [B] Determinism check: foolish_n1 == foolish_n1_chk"; \
	"$$S2" build --native "$$ROOT/selfhost/main.fooli" -o "$$ROOT/build/foolish_n1_chk"; \
	cmp "$$ROOT/build/foolish_n1" "$$ROOT/build/foolish_n1_chk"; \
	echo "  OK  byte-for-byte deterministic build/foolish_n1"; \
	echo "==> [C] ELF64 & disassembly check (0 PT_INTERP, .symtab, 0 bad/unknown)"; \
	hdr=$$(readelf -h "$$ROOT/build/foolish_n1"); \
	echo "$$hdr" | grep -q "ELF64" || { echo "FAIL: foolish_n1 is not ELF64"; echo "$$hdr"; exit 1; }; \
	echo "$$hdr" | grep -q "EXEC" || { echo "FAIL: foolish_n1 is not ET_EXEC"; echo "$$hdr"; exit 1; }; \
	echo "$$hdr" | grep -q "Advanced Micro Devices X86-64" || { echo "FAIL: foolish_n1 is not EM_X86_64"; echo "$$hdr"; exit 1; }; \
	ph=$$(readelf -l "$$ROOT/build/foolish_n1"); \
	if echo "$$ph" | awk '$$1 == "INTERP" { found=1 } END { exit !found }'; then \
		echo "FAIL: foolish_n1 contains PT_INTERP"; echo "$$ph"; exit 1; \
	fi; \
	readelf -S "$$ROOT/build/foolish_n1" | grep -q '\.comment' || { echo "FAIL: missing .comment in foolish_n1"; exit 1; }; \
	readelf -p .comment "$$ROOT/build/foolish_n1" | grep -q "Foolish v2.4.0 (native x86_64) - made by CarMezz (and gemini)" || { echo "FAIL: missing watermark in foolish_n1 .comment"; exit 1; }; \
	readelf -S "$$ROOT/build/foolish_n1" | grep -q '\.symtab' || { echo "FAIL: missing .symtab in foolish_n1"; exit 1; }; \
	readelf -s "$$ROOT/build/foolish_n1" | grep -q "cli_main" || { echo "FAIL: missing cli_main in foolish_n1 .symtab"; exit 1; }; \
	if [ -n "$$OBJD" ]; then \
		dis=$$($$OBJD -d "$$ROOT/build/foolish_n1" 2>&1); \
		if echo "$$dis" | grep -qE '\(bad\)|<unknown>'; then \
			echo "FAIL: invalid instruction in disassembly of foolish_n1:"; \
			echo "$$dis" | grep -nE -C 2 '\(bad\)|<unknown>' | head -n 30; \
			exit 1; \
		fi; \
		echo "  OK  $$OBJD -d build/foolish_n1 (0 (bad), 0 <unknown>)"; \
	fi; \
	echo "  OK  readelf -h -l -s build/foolish_n1 (ET_EXEC, EM_X86_64, 0 PT_INTERP, .symtab)"; \
	if [ -z "$$RUNNER" ]; then \
		echo "SKIP [D] x86_64 execution & foolish_n1 == foolish_n2 bootstrap on $$HOST_ARCH (qemu-x86_64 not installed)"; \
		echo "==> make selfhost-native: PASSED (steps A-C verified on $$HOST_ARCH)"; \
	else \
		N1="$$TMPD/foolish_n1"; \
		cp "$$ROOT/build/foolish_n1" "$$N1"; chmod +x "$$N1"; \
		exec_x64() { \
			if [ "$$RUNNER" = "direct" ]; then "$$@"; else "$$RUNNER" "$$@"; fi; \
		}; \
		echo "==> [D] Executing foolish_n1 ($$RUNNER)"; \
		ver=$$(exec_x64 "$$N1" --version); \
		echo "  $$ver"; \
		test "$$ver" = "Foolish 2.4.0"; \
		exec_x64 "$$N1" info --ascii > "$$TMPD/n1_info.txt"; \
		grep -q "Foolish 2.4.0" "$$TMPD/n1_info.txt"; \
		echo "  OK  foolish_n1 --version & info --ascii"; \
		exec_x64 "$$N1" build --native "$$ROOT/examples/hello.fooli" -o "$$TMPD/n1_hello"; \
		chmod +x "$$TMPD/n1_hello"; \
		exec_x64 "$$TMPD/n1_hello" > "$$TMPD/n1_hello.out"; \
		grep -q "Liftoff!" "$$TMPD/n1_hello.out"; \
		exec_x64 "$$N1" build --native "$$ROOT/examples/fib.fooli" -o "$$TMPD/n1_fib"; \
		chmod +x "$$TMPD/n1_fib"; \
		exec_x64 "$$TMPD/n1_fib" > "$$TMPD/n1_fib.out"; \
		grep -q "Recursive fib(10) = 55" "$$TMPD/n1_fib.out"; \
		echo "  OK  foolish_n1 build --native hello.fooli & fib.fooli"; \
		exec_x64 "$$N1" build --native "$$ROOT/selfhost/main.fooli" -o "$$ROOT/build/foolish_n2"; \
		cmp "$$ROOT/build/foolish_n1" "$$ROOT/build/foolish_n2"; \
		echo "NATIVE SELF-HOST BOOTSTRAP OK: foolish_n1 == foolish_n2 (0% C, 0% libc)"; \
	fi

test-native: selfhost-native
	@set -e; \
	ROOT="$(CURDIR)"; \
	TMPD="$${TMPDIR:-/tmp}/foolish_test_nat_$$$$"; \
	mkdir -p "$$TMPD"; \
	trap 'rm -rf "$$TMPD"' EXIT; \
	run_bin() { \
		src="$$1"; name="$$2"; \
		if "$$src" --version >/dev/null 2>&1; then \
			echo "$$src"; \
		else \
			dst="$$TMPD/$$name"; \
			cp "$$src" "$$dst"; \
			chmod +x "$$dst"; \
			echo "$$dst"; \
		fi; \
	}; \
	S0=$$(run_bin "$$ROOT/$(TARGET)" "foolish_s0"); \
	S2=$$(run_bin "$$ROOT/build/foolish_s2" "foolish_s2"); \
	OBJD=""; \
	if command -v llvm-objdump >/dev/null 2>&1; then OBJD="llvm-objdump"; \
	elif command -v objdump >/dev/null 2>&1; then OBJD="objdump"; fi; \
	HOST_ARCH=$$(uname -m 2>/dev/null || echo unknown); \
	RUNNER=""; \
	case "$$HOST_ARCH" in \
		x86_64|amd64) RUNNER="direct" ;; \
		*) if command -v qemu-x86_64 >/dev/null 2>&1; then RUNNER="qemu-x86_64"; fi ;; \
	esac; \
	check_elf() { \
		bin="$$1"; label="$$2"; \
		hdr=$$(readelf -h "$$bin"); \
		echo "$$hdr" | grep -q "ELF64" || { echo "FAIL: $$label is not ELF64"; echo "$$hdr"; exit 1; }; \
		echo "$$hdr" | grep -q "Advanced Micro Devices X86-64" || { echo "FAIL: $$label is not x86_64"; echo "$$hdr"; exit 1; }; \
		ph=$$(readelf -l "$$bin"); \
		if echo "$$ph" | awk '$$1 == "INTERP" { found=1 } END { exit !found }'; then \
			echo "FAIL: $$label contains PT_INTERP"; echo "$$ph"; exit 1; \
		fi; \
		readelf -p .comment "$$bin" | grep -q "Foolish v2.4.0 (native x86_64) - made by CarMezz (and gemini)" || { echo "FAIL: missing watermark in .comment of $$label"; exit 1; }; \
		if [ -n "$$OBJD" ]; then \
			dis=$$($$OBJD -d "$$bin" 2>&1); \
			if echo "$$dis" | grep -qE '\(bad\)|<unknown>'; then \
				echo "FAIL: invalid instruction in disassembly of $$label:"; \
				echo "$$dis" | grep -nE -C 2 '\(bad\)|<unknown>'; \
				exit 1; \
			fi; \
			echo "$$dis" | grep -qE 'ret|syscall|ud2|hlt' || { echo "FAIL: suspicious empty disassembly for $$label"; echo "$$dis"; exit 1; }; \
		fi; \
	}; \
	check_pe() { \
		pe="$$1"; label="$$2"; exp_subsys="$$3"; exp_imp="$$4"; \
		printf '%s\n' \
			'import struct, sys' \
			'path, subsys_exp, imp_exp = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])' \
			'd = open(path, "rb").read()' \
			'assert len(d) >= 0x400 and d[:2] == b"MZ", "bad MZ"' \
			'lfanew = struct.unpack_from("<I", d, 0x3C)[0]' \
			'assert lfanew >= 0x80 and d[lfanew:lfanew+4] == b"PE\x00\x00", "bad PE sig"' \
			'assert b"Foolish v2.4.0 PE32+\r\nmade by CarMezz (and gemini)\r\n$$" in d[0x40:lfanew], "missing DOS stub signature"' \
			'coff = lfanew + 4' \
			'mach, nsec, ts, psym, nsym, optsz, chars = struct.unpack_from("<HHIIIHH", d, coff)' \
			'assert mach == 0x8664 and optsz == 240, f"bad COFF {hex(mach)} {optsz}"' \
			'opt = coff + 20' \
			'assert struct.unpack_from("<H", d, opt)[0] == 0x020B, "bad PE32+ magic"' \
			'ep = struct.unpack_from("<I", d, opt + 16)[0]' \
			'salign, falign = struct.unpack_from("<II", d, opt + 32)' \
			'assert salign == 0x1000 and falign == 0x200, "bad align"' \
			'subsys = struct.unpack_from("<H", d, opt + 68)[0]' \
			'assert subsys == subsys_exp, f"subsystem {subsys} != {subsys_exp}"' \
			'assert struct.unpack_from("<I", d, opt + 108)[0] == 16, "bad ndirs"' \
			'dirs = [struct.unpack_from("<II", d, opt + 112 + i*8) for i in range(16)]' \
			'secs = []' \
			'so = opt + optsz' \
			'for i in range(nsec):' \
			'    nm = d[so:so+8].rstrip(b"\x00").decode("ascii", "replace")' \
			'    vsz, va, rsz, rptr = struct.unpack_from("<IIII", d, so + 8)' \
			'    secs.append((nm, vsz, va, rsz, rptr))' \
			'    so += 40' \
			'def rva2off(rva):' \
			'    for nm, vsz, va, rsz, rptr in secs:' \
			'        if va <= rva < va + max(vsz, rsz) and rsz > 0:' \
			'            return rptr + (rva - va)' \
			'    return None' \
			'text_sec = [s for s in secs if s[0] == ".text"]' \
			'assert len(text_sec) == 1 and text_sec[0][2] <= ep < text_sec[0][2] + text_sec[0][1], "bad EP"' \
			'rel_rva, rel_sz = dirs[5]' \
			'assert rel_rva != 0 and rel_sz >= 12, "missing .reloc"' \
			'ro = rva2off(rel_rva)' \
			'assert ro is not None, ".reloc unmapped"' \
			'p_rva, blk_sz = struct.unpack_from("<II", d, ro)' \
			'assert 8 <= blk_sz <= rel_sz, "bad .reloc block"' \
			'imp_rva, imp_sz = dirs[1]' \
			'if imp_exp:' \
			'    assert imp_rva != 0 and imp_sz >= 40, "missing .idata"' \
			'    io = rva2off(imp_rva)' \
			'    assert io is not None, ".idata unmapped"' \
			'    oft, _, _, name_rva, ft = struct.unpack_from("<IIIII", d, io)' \
			'    no = rva2off(name_rva)' \
			'    dll = d[no:d.index(b"\x00", no)].decode()' \
			'    assert dll.upper() == "KERNEL32.DLL", f"bad dll {dll}"' \
			'    to = rva2off(oft)' \
			'    names = []' \
			'    for k in range(8):' \
			'        e = struct.unpack_from("<Q", d, to + k*8)[0]' \
			'        if e == 0: break' \
			'        ho = rva2off(e) + 2' \
			'        names.append(d[ho:d.index(b"\x00", ho)].decode())' \
			'    assert names == ["GetStdHandle", "WriteFile", "ExitProcess", "LoadLibraryA", "GetProcAddress", "VirtualAlloc", "VirtualFree"], f"bad imports {names}"' \
			'    assert dirs[12][0] == ft and dirs[12][1] == 64, "bad IAT dir"' \
			'else:' \
			'    assert imp_rva == 0 and imp_sz == 0, "unexpected DLL imports in UEFI image"' \
			> "$$TMPD/check_pe.py"; \
		python3 "$$TMPD/check_pe.py" "$$pe" "$$exp_subsys" "$$exp_imp"; \
		if [ -n "$$OBJD" ]; then \
			dis=$$($$OBJD -d "$$pe" 2>&1); \
			if echo "$$dis" | grep -qE '\(bad\)|<unknown>'; then \
				echo "FAIL: invalid instruction in disassembly of $$label:"; \
				echo "$$dis" | grep -nE -C 2 '\(bad\)|<unknown>'; \
				exit 1; \
			fi; \
			echo "$$dis" | grep -qE 'ret|hlt|call' || { echo "FAIL: suspicious empty disassembly for $$label"; echo "$$dis"; exit 1; }; \
		fi; \
	}; \
	echo "==> Native IR dump check (--emit-ir)"; \
	"$$S2" build --emit-ir "$$ROOT/examples/fib.fooli" -o "$$TMPD/fib.ir"; \
	grep -q "fn fib_rec" "$$TMPD/fib.ir"; \
	grep -q "call" "$$TMPD/fib.ir"; \
	echo "  OK  --emit-ir examples/fib.fooli"; \
	echo "==> Building hosted native ELF64 binaries (0% C, no gcc/clang/ld)"; \
	for f in $(NATIVE_HOSTED); do \
		stem=$$(basename "$$f" .fooli); \
		out="$$TMPD/nat_$$stem"; \
		"$$S2" build --native "$$ROOT/$$f" -o "$$out"; \
		check_elf "$$out" "$$f"; \
		readelf -S "$$out" | grep -q '\.symtab' || { echo "FAIL: missing .symtab in $$f"; exit 1; }; \
		if [ "$$stem" = "09_v20b_features" ]; then \
			readelf -s "$$out" | grep -q "v20b_exported_add" || { echo "FAIL: missing @export v20b_exported_add in $$f"; exit 1; }; \
		fi; \
		if [ "$$RUNNER" = "direct" ]; then \
			set +e; \
			(cd "$$TMPD" && "$$S0" run "$$ROOT/$$f") > "$$TMPD/ref.out" 2>"$$TMPD/ref.err"; rc_ref=$$?; \
			"$$out" > "$$TMPD/nat.out" 2>"$$TMPD/nat.err"; rc_nat=$$?; \
			set -e; \
			test "$$rc_ref" = "$$rc_nat" || { echo "FAIL: exit code mismatch on $$f (ref=$$rc_ref nat=$$rc_nat)"; exit 1; }; \
			diff -u "$$TMPD/ref.out" "$$TMPD/nat.out" || { echo "FAIL: stdout mismatch on $$f"; exit 1; }; \
			echo "  OK  $$f (ELF64+.symtab+disasm+run match, rc=$$rc_nat)"; \
		elif [ -n "$$RUNNER" ]; then \
			set +e; \
			(cd "$$TMPD" && "$$S0" run "$$ROOT/$$f") > "$$TMPD/ref.out" 2>"$$TMPD/ref.err"; rc_ref=$$?; \
			"$$RUNNER" "$$out" > "$$TMPD/nat.out" 2>"$$TMPD/nat.err"; rc_nat=$$?; \
			set -e; \
			test "$$rc_ref" = "$$rc_nat" || { echo "FAIL: exit code mismatch on $$f (ref=$$rc_ref nat=$$rc_nat)"; exit 1; }; \
			diff -u "$$TMPD/ref.out" "$$TMPD/nat.out" || { echo "FAIL: stdout mismatch on $$f"; exit 1; }; \
			echo "  OK  $$f (ELF64+.symtab+disasm+$$RUNNER match, rc=$$rc_nat)"; \
		else \
			echo "  OK  $$f (ELF64+.symtab+disasm valid; execution skipped on $$HOST_ARCH without qemu-x86_64)"; \
		fi; \
	done; \
	echo "==> Hosted runtime safety tests (negative rc=1 + stderr)"; \
	run_safety_neg() { \
		name="$$1"; shift; \
		src="$$TMPD/safe_$$name.fooli"; bin="$$TMPD/safe_$$name"; \
		: > "$$src"; \
		while [ "$$1" != "--" ]; do printf '%s\n' "$$1" >> "$$src"; shift; done; \
		shift; expect="$$1"; \
		"$$S2" build --native "$$src" -o "$$bin"; \
		check_elf "$$bin" "safety/$$name"; \
		readelf -s "$$bin" | grep -q "_fl_rt_panic" || { echo "FAIL: missing _fl_rt_panic in safety/$$name"; exit 1; }; \
		python3 -c 'import sys; assert sys.argv[2].encode() in open(sys.argv[1], "rb").read(), "missing panic msg"' "$$bin" "$$expect"; \
		if [ "$$RUNNER" = "direct" ]; then \
			set +e; "$$bin" >"$$TMPD/sn.out" 2>"$$TMPD/sn.err"; rc=$$?; set -e; \
			test "$$rc" = 1 || { echo "FAIL: safety/$$name rc=$$rc (expected 1)"; cat "$$TMPD/sn.err"; exit 1; }; \
			grep -q "$$expect" "$$TMPD/sn.err" || { echo "FAIL: safety/$$name stderr missing '$$expect'"; cat "$$TMPD/sn.err"; exit 1; }; \
			echo "  OK  safety/$$name (rc=1, stderr verified)"; \
		elif [ -n "$$RUNNER" ]; then \
			set +e; "$$RUNNER" "$$bin" >"$$TMPD/sn.out" 2>"$$TMPD/sn.err"; rc=$$?; set -e; \
			test "$$rc" = 1 || { echo "FAIL: safety/$$name rc=$$rc (expected 1)"; cat "$$TMPD/sn.err"; exit 1; }; \
			grep -q "$$expect" "$$TMPD/sn.err" || { echo "FAIL: safety/$$name stderr missing '$$expect'"; cat "$$TMPD/sn.err"; exit 1; }; \
			echo "  OK  safety/$$name (rc=1, $$RUNNER stderr verified)"; \
		else \
			echo "  OK  safety/$$name (ELF64+_fl_rt_panic+msg verified; exec skipped on $$HOST_ARCH)"; \
		fi; \
	}; \
	run_safety_neg "oob" 'arr: [int; 3] = [1, 2, 3]' 'i: int = 5' 'show arr[i]' -- "Index out of bounds"; \
	run_safety_neg "oob_neg" 'arr: [int; 3] = [1, 2, 3]' 'i: int = -1' 'show arr[i]' -- "Index out of bounds"; \
	run_safety_neg "null_deref" 'p: *int = null' 'show *p' -- "Null pointer dereference"; \
	run_safety_neg "null_fn" 'f: fn(int) -> int = null' 'show f(1)' -- "Null pointer dereference"; \
	run_safety_neg "div0" 'a: int = 10' 'b: int = 0' 'show a / b' -- "Division by zero"; \
	run_safety_neg "div_ov" 'a: int = -9223372036854775807 - 1' 'b: int = -1' 'show a / b' -- "Integer division overflow"; \
	run_safety_neg "assert_msg" 'assert false, "boom"' -- "boom"; \
	echo "==> Building freestanding native ELF64: examples/kernel_stub.fooli"; \
	kout="$$TMPD/nat_kernel_stub.elf"; \
	"$$S2" build --native --freestanding "$$ROOT/examples/kernel_stub.fooli" -o "$$kout"; \
	check_elf "$$kout" "examples/kernel_stub.fooli (--freestanding)"; \
	readelf -S "$$kout" | grep -q '\.symtab' || { echo "FAIL: missing .symtab in kernel_stub.elf"; exit 1; }; \
	readelf -s "$$kout" | grep -q 'kernel_main\|kmain\|_start' || { echo "FAIL: missing entry symbol in kernel_stub.elf .symtab"; readelf -s "$$kout"; exit 1; }; \
	if [ -n "$$OBJD" ]; then \
		if $$OBJD -d "$$kout" | grep -qw "syscall"; then \
			echo "FAIL: freestanding kernel_stub.elf contains syscall instruction"; \
			exit 1; \
		fi; \
	fi; \
	echo "  OK  examples/kernel_stub.fooli (freestanding ELF64+.symtab+disasm, 0 syscall)"; \
	echo "==> Building freestanding native ELF64: examples/os_hello/kernel.fooli"; \
	okout="$$TMPD/nat_os_kernel.elf"; \
	"$$S2" build --native --freestanding "$$ROOT/examples/os_hello/kernel.fooli" -o "$$okout"; \
	check_elf "$$okout" "examples/os_hello/kernel.fooli (--freestanding)"; \
	readelf -s "$$okout" | grep -q "kernel_main" || { echo "FAIL: missing kernel_main in os_hello kernel.elf .symtab"; readelf -s "$$okout"; exit 1; }; \
	if [ -n "$$OBJD" ]; then \
		if $$OBJD -d "$$okout" | grep -qw "syscall"; then \
			echo "FAIL: freestanding os_hello kernel.elf contains syscall instruction"; \
			exit 1; \
		fi; \
	fi; \
	echo "  OK  examples/os_hello/kernel.fooli (freestanding ELF64+.symtab+disasm, 0 syscall)"; \
	echo "==> Building PE32+ UEFI applications (0% C, no clang/lld)"; \
	"$$S2" build --native --target uefi-x64 "$$ROOT/examples/v09_uefi_stub.fooli" -o "$$TMPD/v09_uefi_stub.efi"; \
	check_pe "$$TMPD/v09_uefi_stub.efi" "examples/v09_uefi_stub.fooli (uefi-x64)" 10 0; \
	echo "  OK  examples/v09_uefi_stub.fooli -> PE32+ UEFI (Subsystem=10, 0 imports, .reloc+disasm valid)"; \
	"$$S2" build --native --target uefi-x64 "$$ROOT/examples/os_hello/boot.fooli" -o "$$TMPD/BOOTX64.EFI"; \
	check_pe "$$TMPD/BOOTX64.EFI" "examples/os_hello/boot.fooli (uefi-x64)" 10 0; \
	echo "  OK  examples/os_hello/boot.fooli -> PE32+ BOOTX64.EFI (Subsystem=10, 0 imports, .reloc+disasm valid)"; \
	echo "==> Building PE32+ Windows x64 executables (0% C, no clang/lld)"; \
	"$$S2" build --native --target win-x64 "$$ROOT/examples/hello.fooli" -o "$$TMPD/hello.exe"; \
	check_pe "$$TMPD/hello.exe" "examples/hello.fooli (win-x64)" 3 1; \
	echo "  OK  examples/hello.fooli -> PE32+ hello.exe (Subsystem=3, KERNEL32.dll IAT+disasm valid)"; \
	"$$S2" build --native --target win-x64 "$$ROOT/examples/fib.fooli" -o "$$TMPD/fib.exe"; \
	check_pe "$$TMPD/fib.exe" "examples/fib.fooli (win-x64)" 3 1; \
	echo "  OK  examples/fib.fooli -> PE32+ fib.exe (Subsystem=3, KERNEL32.dll IAT+disasm valid)"; \
	"$$S2" build --native --target win-x64 "$$ROOT/tests/native/09_v20b_features.fooli" -o "$$TMPD/v20b.exe"; \
	check_pe "$$TMPD/v20b.exe" "tests/native/09_v20b_features.fooli (win-x64)" 3 1; \
	echo "  OK  tests/native/09_v20b_features.fooli -> PE32+ v20b.exe (Subsystem=3, KERNEL32.dll IAT+disasm valid)"; \
	echo "==> Native determinism check (ELF64 + PE32+)"; \
	"$$S2" build --native "$$ROOT/examples/fib.fooli" -o "$$TMPD/fib_det1"; \
	"$$S2" build --native "$$ROOT/examples/fib.fooli" -o "$$TMPD/fib_det2"; \
	cmp "$$TMPD/fib_det1" "$$TMPD/fib_det2"; \
	"$$S2" build --native --target uefi-x64 "$$ROOT/examples/os_hello/boot.fooli" -o "$$TMPD/boot_det1.efi"; \
	"$$S2" build --native --target uefi-x64 "$$ROOT/examples/os_hello/boot.fooli" -o "$$TMPD/boot_det2.efi"; \
	cmp "$$TMPD/boot_det1.efi" "$$TMPD/boot_det2.efi"; \
	"$$S2" build --native --target win-x64 "$$ROOT/examples/hello.fooli" -o "$$TMPD/hello_det1.exe"; \
	"$$S2" build --native --target win-x64 "$$ROOT/examples/hello.fooli" -o "$$TMPD/hello_det2.exe"; \
	cmp "$$TMPD/hello_det1.exe" "$$TMPD/hello_det2.exe"; \
	echo "  OK  byte-for-byte deterministic ELF64 & PE32+ output"; \
	echo "==> Native --no-opt & extended x86_64 asm checks"; \
	"$$S2" build --native --no-opt "$$ROOT/tests/native/14_opt_correctness.fooli" -o "$$TMPD/nat_14_noopt"; \
	check_elf "$$TMPD/nat_14_noopt" "tests/native/14_opt_correctness.fooli (--no-opt)"; \
	opt_sz=$$(readelf -SW "$$TMPD/nat_14_opt_correctness" | awk '{ for (i=1; i<=NF; i++) if ($$i == ".text") { print "0x"$$(i+4); exit } }'); \
	noopt_sz=$$(readelf -SW "$$TMPD/nat_14_noopt" | awk '{ for (i=1; i<=NF; i++) if ($$i == ".text") { print "0x"$$(i+4); exit } }'); \
	echo "  OK  14_opt_correctness .text: opt=$$((opt_sz)) bytes, no-opt=$$((noopt_sz)) bytes"; \
	if [ -n "$$RUNNER" ]; then \
		if [ "$$RUNNER" = "direct" ]; then "$$TMPD/nat_14_noopt" > "$$TMPD/noopt.out"; "$$TMPD/nat_14_opt_correctness" > "$$TMPD/opt.out"; \
		else "$$RUNNER" "$$TMPD/nat_14_noopt" > "$$TMPD/noopt.out"; "$$RUNNER" "$$TMPD/nat_14_opt_correctness" > "$$TMPD/opt.out"; fi; \
		diff -u "$$TMPD/opt.out" "$$TMPD/noopt.out" || { echo "FAIL: --no-opt stdout mismatch on 14_opt_correctness"; exit 1; }; \
	fi; \
	printf '%s\n' \
		'raw struct Desc10' \
		'    lim: u16' \
		'    base: u64' \
		'end' \
		'fn test_asm_all(p: *u8) -> u64' \
		'    lo: u64 = 0' \
		'    hi: u64 = 0' \
		'    cr: u64 = 0' \
		'    a: u64 = 1' \
		'    b: u64 = 2' \
		'    c: u64 = 3' \
		'    val: u8 = 0' \
		'    valw: u16 = 0' \
		'    vall: u32 = 0' \
		'    port: u16 = 0x3F8' \
		'    d: Desc10' \
		'    asm("rdtsc", out("=a", lo), out("=d", hi))' \
		'    asm("cpuid", inout("+a", a), inout("+c", c))' \
		'    asm("mov %%cr3, %0", out("=r", cr))' \
		'    asm("mov %0, %%cr3", in("r", cr))' \
		'    asm("lgdt %0", in("r", addr_of(d)))' \
		'    asm("lidt %0", in("r", addr_of(d)))' \
		'    asm("invlpg %0", in("r", p))' \
		'    asm("rdmsr", out("=a", lo), out("=d", hi), in("c", c))' \
		'    asm("wrmsr", in("a", lo), in("d", hi), in("c", c))' \
		'    asm("outb %0, %1", in("a", val), in("Nd", port))' \
		'    asm("inb %1, %0", out("=a", val), in("Nd", port))' \
		'    asm("outw %0, %1", in("a", valw), in("Nd", 0x80))' \
		'    asm("inw %1, %0", out("=a", valw), in("Nd", 0x80))' \
		'    asm("outl %0, %1", in("a", vall), in("Nd", port))' \
		'    asm("inl %1, %0", out("=a", vall), in("Nd", port))' \
		'    asm("add %1, %0; sub %2, %0; xor %1, %0; xchg %1, %0", inout("+r", a), inout("+r", b), in("r", c), clobber("cc"))' \
		'    asm("cli; sti; hlt; pause; nop; mfence; lfence; sfence", clobber("memory"))' \
		'    return lo + hi + cr + a + b + (val as u64) + (valw as u64) + (vall as u64)' \
		'end' \
		'fn kernel_main() -> u64' \
		'    buf: [u8; 8]' \
		'    return test_asm_all(addr_of(buf[0]))' \
		'end' > "$$TMPD/asm_ext_test.fooli"; \
	"$$S2" build --native --freestanding "$$TMPD/asm_ext_test.fooli" -o "$$TMPD/asm_ext_test.elf"; \
	check_elf "$$TMPD/asm_ext_test.elf" "extended x86_64 asm (--freestanding)"; \
	if [ -n "$$OBJD" ]; then \
		sfx=""; $$OBJD --version 2>/dev/null | grep -qi "GNU objdump" && sfx="-M suffix"; adis=$$($$OBJD -d $$sfx "$$TMPD/asm_ext_test.elf"); \
		echo "$$adis" | grep -qw "syscall" && { echo "FAIL: syscall in freestanding asm_ext_test.elf"; exit 1; }; \
		for ins in rdtsc cpuid cr3 lgdt lidt invlpg rdmsr wrmsr outb inb outw inw outl inl mfence lfence sfence xchg; do \
			echo "$$adis" | grep -q "$$ins" || { echo "FAIL: missing $$ins in asm_ext_test.elf"; exit 1; }; \
		done; \
		echo "  OK  extended x86_64 asm (rdtsc/cpuid/cr3/lgdt/lidt/invlpg/rdmsr/wrmsr/io/fences/alu verified, 0 syscall)"; \
	fi; \
	printf 'fn bad_asm()\n    asm("vmxon %%rax")\nend\nfn main() -> i32\n    return 0\nend\n' > "$$TMPD/neg_asm.fooli"; \
	set +e; \
	"$$S2" build --native "$$TMPD/neg_asm.fooli" -o "$$TMPD/neg_asm" >"$$TMPD/neg_asm.out" 2>"$$TMPD/neg_asm.err"; rc=$$?; \
	set -e; \
	test "$$rc" != 0; \
	grep -q '\^' "$$TMPD/neg_asm.err"; \
	echo "  OK  negative: unsupported asm rejected with caret"; \
	echo "==> Native negative test (unsupported feature with caret)"; \
	printf 'fn main() -> i32\n    m: Json = null\n    _ = m\n    return 0\nend\n' > "$$TMPD/neg_nat.fooli"; \
	set +e; \
	"$$S2" build --native "$$TMPD/neg_nat.fooli" -o "$$TMPD/neg_nat" >"$$TMPD/neg_nat.out" 2>"$$TMPD/neg_nat.err"; rc=$$?; \
	set -e; \
	test "$$rc" != 0; \
	grep -q "Native backend (v2.4) does not yet support" "$$TMPD/neg_nat.err"; \
	grep -q '\^' "$$TMPD/neg_nat.err"; \
	echo "  OK  negative: unsupported construct rejected with caret"; \
	echo "==> Native semantic/type negative tests (check --native & build --native)"; \
	run_type_neg() { \
		name="$$1"; code="$$2"; \
		src="$$TMPD/type_neg_$$name.fooli"; \
		printf '%s\n' "$$code" > "$$src"; \
		set +e; \
		"$$S2" check --native "$$src" >"$$TMPD/tn.out" 2>"$$TMPD/tn.err"; rc_chk=$$?; \
		set -e; \
		test "$$rc_chk" != 0 || { echo "FAIL: check --native unexpectedly accepted type_neg/$$name"; exit 1; }; \
		grep -q '\^' "$$TMPD/tn.err" || { echo "FAIL: check --native missing caret on type_neg/$$name"; cat "$$TMPD/tn.err"; exit 1; }; \
		set +e; \
		"$$S2" build --native "$$src" -o "$$TMPD/tn_bin_$$name" >"$$TMPD/tn.out" 2>"$$TMPD/tn.err"; rc_bld=$$?; \
		set -e; \
		test "$$rc_bld" != 0 || { echo "FAIL: build --native unexpectedly accepted type_neg/$$name"; exit 1; }; \
		grep -q '\^' "$$TMPD/tn.err" || { echo "FAIL: build --native missing caret on type_neg/$$name"; cat "$$TMPD/tn.err"; exit 1; }; \
		echo "  OK  negative type: $$name (check --native & build --native rejected with ^)"; \
	}; \
	run_type_neg "int_str" 'x: int = "abc"'; \
	run_type_neg "map_empty_list" 'm: map[str, int] = []'; \
	run_type_neg "map_int_list" 'm: map[str, int] = [1, 2]'; \
	run_type_neg "untyped_empty_list" 'a = []'; \
	run_type_neg "assert_call_syntax" 'assert(1 == 2, "x")'; \
	if [ -z "$$RUNNER" ]; then \
		echo "NOTE: x86_64 execution was skipped on $$HOST_ARCH (qemu-x86_64 not installed); all ELF64/PE32+ headers, symbols, imports, relocs, and disassemblies passed."; \
	fi; \
	echo "==> make test-native: ALL PASSED"

clean:
	rm -f $(OBJS) *.o examples/*.o examples/os_hello/*.o $(TARGET) $(TARGET).exe
	rm -rf build examples/v08_project/build examples/os_hello/build build_test
