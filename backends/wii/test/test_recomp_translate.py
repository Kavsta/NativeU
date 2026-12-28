import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).parent.parent
sys.path.insert(0, str(ROOT / "recomp/translate"))

from decode import Program, name_of
import emit as emit_module
from emit import REPLACED, check_replaced, emit, emit_function, function_name, picture_scale
from functions import find_functions


def candidates():
    yield ROOT / "extracted/sys/main.dol"


DOL = next((path for path in candidates() if path.exists()), None)


REPLACED.update({0x80139830: ("KPADRead", "input_read();"), 0x801455e0: ("OSPanic", "guest_panic();")})


class Instructions(unittest.TestCase):
    def case(self, word, name, text):
        self.assertEqual(name_of(word), name)
        self.assertEqual(emit(0, word, name), text)

    def test_add_immediate_shifted(self):
        self.case(0x3c608000, "addis", "cpu.r[3] = 0x80000000u;")

    def test_load_uses_register_zero_as_zero(self):
        self.case(0x80600010, "lwz", "cpu.r[3] = rd32((uint32_t)(16));")

    def test_store_with_update_writes_base_last(self):
        # Through r1, the stack: always memory, so the store skips the hardware check.
        self.case(0x9421ffe0, "stwu", "{ uint32_t e = (cpu.r[1] + -32); wr32s(e, cpu.r[1]); cpu.r[1] = e; }")
        self.case(0x9423ffe0, "stwu", "{ uint32_t e = (cpu.r[3] + -32); wr32(e, cpu.r[1]); cpu.r[3] = e; }")

    def test_rotate_mask(self):
        self.case(0x5464043e, "rlwinm", "cpu.r[4] = rotl(cpu.r[3], 0) & 0xffffu;")

    def test_record_form_sets_condition(self):
        self.case(0x7c632215, "add", "cpu.r[3] = cpu.r[3] + cpu.r[4];cpu.cr[0] = cr_compare((int32_t)cpu.r[3], 0);")

    def test_time_base_reads_are_runtime_calls(self):
        self.case(0x7c6d42e6, "mftb", "cpu.r[3] = (uint32_t)(guest_time_base() >> 32);")
        self.case(0x7c8c42e6, "mftb", "cpu.r[4] = (uint32_t)guest_time_base();")

    def test_setting_the_clock_reaches_the_runtime(self):
        self.case(0x7c7c43a6, "mtspr", "cpu.spr[284] = cpu.r[3]; guest_time_base_set(0, cpu.r[3]);")
        self.case(0x7c7d43a6, "mtspr", "cpu.spr[285] = cpu.r[3]; guest_time_base_set(1, cpu.r[3]);")

    def test_a_cache_hint_does_nothing(self):
        self.case(0x7c0435ec, "dcba", ";")

    def test_overflow_form_writes_overflow(self):
        self.case(0x7c632614, "add", "cpu.r[3] = add_overflow(cpu.r[3], cpu.r[4], 0);")

    def test_float_record_form_copies_status(self):
        self.case(0xfc20102b, "fadd", "cpu.f[1] = cpu.f[0] + cpu.f[2]; cpu.cr[1] = (uint8_t)(cpu.fpscr >> 28);")

    def test_fctiwz_doesnt_read_the_rounding_mode(self):
        self.case(0xfc20101e, "fctiwz", "cpu.f[1] = float_to_int(cpu.f[2], ROUND_TOWARD_ZERO);")
        self.case(0xfc20101c, "fctiw", "cpu.f[1] = float_to_int(cpu.f[2], cpu.fpscr & FPSCR_ROUNDING);")

    def test_a_call_to_the_next_line_only_sets_the_link_register(self):
        start = 0x80100000
        words = {start: 0x48000005, start + 4: 0x7c6802a6, start + 8: 0x4e800020}

        class Words:
            word = staticmethod(words.__getitem__)

        text, _, _ = emit_function(Words, start, set(words), {start})
        self.assertIn(f"cpu.lr = 0x{start + 4:x}u;", text)
        self.assertNotIn("dispatch", text)

    def test_replaced_function_keeps_only_its_body(self):
        start = next(iter(a for a, v in REPLACED.items() if v[1] == "guest_panic();"))
        text, _, _ = emit_function(None, start, set(), {start})
        self.assertIn(function_name(start), text)
        self.assertIn("guest_panic();", text)


class CacheLoops(unittest.TestCase):
    """--fold-cache-loops: dcbf/icbi + addi + bdnz written as its result."""

    START = 0x80100000

    def text(self, words, fold=True, charged=False):
        class Words:
            word = staticmethod(dict(zip(range(self.START, self.START + 4 * len(words), 4), words)).__getitem__)

        saved = emit_module.FOLD_CACHE_LOOPS, emit_module.CHARGED
        emit_module.FOLD_CACHE_LOOPS, emit_module.CHARGED = fold, charged
        try:
            return emit_function(Words, self.START, set(range(self.START, self.START + 4 * len(words), 4)), {self.START})[0]
        finally:
            emit_module.FOLD_CACHE_LOOPS, emit_module.CHARGED = saved

    # mtctr r4; dcbf r0,r3; addi r3,r3,32; bdnz -8; blr
    LOOP = [0x7c8903a6, 0x7c0018ac, 0x38630020, 0x4200fff8, 0x4e800020]

    def test_the_loop_becomes_its_result(self):
        text = self.text(self.LOOP)
        self.assertIn("cpu.r[3] += (uint32_t)(32) * cpu.ctr; cpu.ctr = 0; POLL();", text)
        self.assertNotIn("cpu.ctr--", text)
        self.assertNotIn("goto L_", text)

    def test_off_by_default_and_for_charged_titles(self):
        self.assertIn("cpu.ctr--", self.text(self.LOOP, fold=False))
        self.assertIn("cpu.ctr--", self.text(self.LOOP, charged=True))

    def test_only_the_exact_shape_folds(self):
        variants = {
            "dcbz writes": [0x7c8903a6, 0x7c001fec, 0x38630020, 0x4200fff8, 0x4e800020],
            "bdz, not bdnz": [0x7c8903a6, 0x7c0018ac, 0x38630020, 0x4240fff8, 0x4e800020],
            "bdnz with a condition": [0x7c8903a6, 0x7c0018ac, 0x38630020, 0x4102fff8, 0x4e800020],
            "addi into another register": [0x7c8903a6, 0x7c0018ac, 0x38830020, 0x4200fff8, 0x4e800020],
            "a load in the loop": [0x7c8903a6, 0x7c0018ac, 0x80630020, 0x4200fff8, 0x4e800020],
            "a branch to the add": [0x7c8903a6, 0x7c0018ac, 0x38630020, 0x4200fffc, 0x4e800020],
        }
        for reason, words in variants.items():
            with self.subTest(reason):
                self.assertNotIn("* cpu.ctr", self.text(words))

    def test_a_jump_into_the_loop_keeps_it(self):
        # b +8 (into the addi); then the loop.
        words = [0x48000008, 0x7c0018ac, 0x38630020, 0x4200fff8, 0x4e800020]
        self.assertNotIn("* cpu.ctr", self.text(words))


class RegistersAsLocals(unittest.TestCase):
    """--registers-as-locals: emit_module.localize on function texts."""

    def localize(self, text, charged=False):
        saved = emit_module.REGISTERS_AS_LOCALS, emit_module.CHARGED
        emit_module.REGISTERS_AS_LOCALS, emit_module.CHARGED = True, charged
        try:
            return emit_module.localize(text)
        finally:
            emit_module.REGISTERS_AS_LOCALS, emit_module.CHARGED = saved

    def test_a_register_only_added_to_is_written_back(self):
        text = self.localize("void f_1(void) { POLL();\ncpu.r[3] += (uint32_t)(32) * cpu.ctr;\n if (1) { return; }\n}")
        self.assertIn("uint32_t r_3 = cpu.r[3];", text)
        self.assertIn("{ cpu.r[3] = r_3; return; }", text)

    def test_calls_write_back_and_read_again(self):
        text = self.localize("void f_1(void) { POLL();\ncpu.r[4] = cpu.r[3];\n if (1) { cpu.lr = 8u; f_2(); }\n"
                             "cpu.r[5] = cpu.r[4];\n__attribute__((musttail)) return f_3();\n}")
        self.assertIn("{ cpu.r[4] = r_4; cpu.r[5] = r_5; f_2(); r_3 = cpu.r[3]; r_4 = cpu.r[4]; r_5 = cpu.r[5]; }", text)
        self.assertIn("cpu.r[4] = r_4; cpu.r[5] = r_5; __attribute__((musttail)) return f_3();", text)
        self.assertIn("POLL_SAVING(cpu.r[4] = r_4; cpu.r[5] = r_5; , r_3 = cpu.r[3]; r_4 = cpu.r[4]; r_5 = cpu.r[5]; );", text)

    def test_a_call_under_an_if_is_wrapped_whole(self):
        text = self.localize("void f_1(void) { POLL();\ncpu.r[3] = cpu.msr;\ncpu.msr = cpu.r[3]; if (cpu.msr & 0x8000u) interrupts_turned_on();\n}")
        self.assertIn("if (cpu.msr & 0x8000u) { cpu.r[3] = r_3; interrupts_turned_on(); r_3 = cpu.r[3]; }", text)

    def test_counted_checks_keep_their_count(self):
        text = self.localize("void f_1(void) { POLL_COUNTED(7);\ncpu.r[3] = 1;\n}")
        self.assertIn("POLL_COUNTED_SAVING(7, cpu.r[3] = r_3; , r_3 = cpu.r[3]; );", text)

    def test_load_and_store_multiple_are_unrolled(self):
        text = self.localize("void f_1(void) { POLL();\n{ uint32_t e = (cpu.r[1] + 8); for (int i = 29; i < 32; i++, e += 4) wr32s(e, cpu.r[i]); }\n"
                             "{ uint32_t e = (cpu.r[1] + 8); for (int i = 30; i < 32; i++, e += 4) cpu.r[i] = rd32s(e); }\n}")
        self.assertIn("wr32s(e + 0, r_29); wr32s(e + 4, r_30); wr32s(e + 8, r_31);", text)
        self.assertIn("r_30 = rd32s(e + 0); r_31 = rd32s(e + 4);", text)

    def test_left_as_it_was_where_unsafe(self):
        cases = {
            "an index known only at run time": "void f_1(void) { POLL();\n{ uint32_t r = 3; cpu.r[r] = 0; }\n}",
            "a call inside an expression": "void f_1(void) { POLL();\ncpu.r[3] = other(cpu.r[4]);\n}",
            "a declaration of a call": "void f_1(void) { POLL();\n{ extern void idle_wait(void); idle_wait(); }\ncpu.r[3] = 0;\n}",
            "a replaced function": "void f_1(void) { /* OSSomething */ cpu.r[3] = 0; }",
        }
        for reason, text in cases.items():
            with self.subTest(reason):
                self.assertEqual(self.localize(text), text)
        plain = "void f_1(void) { POLL();\ncpu.r[3] = 0;\n}"
        self.assertEqual(self.localize(plain, charged=True), plain)
        self.assertEqual(emit_module.localize(plain), plain)  # Off by default.


class FlatMemory(unittest.TestCase):
    """--flat-memory: flat accesses, except through registers that may hold a hardware address."""

    START = 0x80100000

    def text(self, words, flat=True, charged=False):
        class Words:
            word = staticmethod(dict(zip(range(self.START, self.START + 4 * len(words), 4), words)).__getitem__)

        saved = emit_module.FLAT_MEMORY, emit_module.CHARGED
        emit_module.FLAT_MEMORY, emit_module.CHARGED = flat, charged
        try:
            return emit_function(Words, self.START, set(range(self.START, self.START + 4 * len(words), 4)), {self.START})[0]
        finally:
            emit_module.FLAT_MEMORY, emit_module.CHARGED = saved

    def test_the_pipe_keeps_its_check_and_memory_goes_flat(self):
        # lis r4,0xcc01; stw r3,-0x8000(r4); lwz r5,0(r6); stw r5,8(r1); blr
        text = self.text([0x3c80cc01, 0x9064_8000, 0x80a60000, 0x90a10008, 0x4e800020])
        self.assertIn("wr32((cpu.r[4] + -32768), cpu.r[3]);", text)
        self.assertIn("cpu.r[5] = rd32u((cpu.r[6] + 0));", text)
        self.assertIn("wr32u((cpu.r[1] + 8), cpu.r[5]);", text)  # The stack's own form too.

    def test_a_copy_of_a_hardware_address_keeps_its_check(self):
        # lis r4,0xcc01; mr r5,r4; addi r5,r5,-0x8000; stfs f1,0(r5); psq_st f1,0(r5),0,0; psq_st f1,0(r6),0,0; blr
        text = self.text([0x3c80cc01, 0x7c852378, 0x38a58000, 0xd0250000, 0xf0250000, 0xf0260000, 0x4e800020])
        self.assertIn("wr32((cpu.r[5] + 0), double_to_single(cpu.f[1]));", text)
        self.assertIn("{ uint32_t e = cpu.r[5] + 0; ps_store_inline(e, 0, 0, 1); }", text)
        self.assertIn("{ uint32_t e = cpu.r[6] + 0; ps_store_inline_u(e, 0, 0, 1); }", text)

    def test_a_fixed_address_keeps_its_check(self):
        # lwz r3,0x3000(0); blr
        self.assertIn("rd32((uint32_t)(12288))", self.text([0x80603000, 0x4e800020]))

    def test_stmw_and_lmw_still_go_to_locals(self):
        # stmw r30,8(r1); lmw r30,8(r1); blr
        saved = emit_module.REGISTERS_AS_LOCALS
        emit_module.REGISTERS_AS_LOCALS = True
        try:
            text = emit_module.localize(self.text([0xbfc10008, 0xbbc10008, 0x4e800020]))
        finally:
            emit_module.REGISTERS_AS_LOCALS = saved
        self.assertIn("wr32u(", text)
        self.assertNotIn("cpu.r[i]", text)
        self.assertIn("r_31", text)

    def test_the_title_says_it_defers_interrupts(self):
        for flat, locals_, charged, marked in ((0, 0, 0, False), (1, 0, 0, True), (0, 1, 0, True), (1, 1, 1, False)):
            saved = emit_module.FLAT_MEMORY, emit_module.REGISTERS_AS_LOCALS, emit_module.CHARGED
            emit_module.FLAT_MEMORY, emit_module.REGISTERS_AS_LOCALS, emit_module.CHARGED = bool(flat), bool(locals_), bool(charged)
            try:
                text = emit_module.title_description(b"\0" * 0x100, (0x00010000, 0x52534b45, 0x38), {}, 1, 0, (0, 0, 0))
            finally:
                emit_module.FLAT_MEMORY, emit_module.REGISTERS_AS_LOCALS, emit_module.CHARGED = saved
            self.assertEqual("wii_recomp_title_defers_interrupts" in text, marked, (flat, locals_, charged))

    def test_off_by_default_and_for_charged_titles(self):
        words = [0x80a60000, 0x4e800020]
        self.assertIn("rd32(", self.text(words, flat=False))
        self.assertIn("rd32(", self.text(words, charged=True))
        self.assertIn("rd32u(", self.text(words))


class ReplacedCheck(unittest.TestCase):
    def test_merged_address_fails_loudly(self):
        with self.assertRaises(SystemExit) as caught:
            check_replaced(set(REPLACED) - {0x80139830})
        self.assertIn("0x80139830", str(caught.exception))

    def test_all_found_passes(self):
        check_replaced(set(REPLACED))

    @unittest.skipUnless(DOL, "needs extracted/sys/main.dol")
    def test_real_program(self):
        functions, _ = find_functions(Program(DOL.read_bytes()))
        check_replaced(set(functions))


class PictureScale(unittest.TestCase):
    def scale(self, *arguments):
        saved = sys.argv
        sys.argv = ["emit.py", *arguments]
        try:
            return picture_scale()
        finally:
            sys.argv = saved

    def test_scale_from_the_command_line(self):
        self.assertEqual(self.scale(), (0, 0))  # The console's own.
        self.assertEqual(self.scale("--scale", "3/2"), (3, 2))
        self.assertEqual(self.scale("--all-code", "--scale", "1"), (1, 1))
        for wrong in ("1/2", "5", "0/1", "9/2"):
            with self.assertRaises(SystemExit):
                self.scale("--scale", wrong)


class Charges(unittest.TestCase):
    """A GameCube title's code counts the cycles it runs; a Wii title's is as it was."""

    START = 0x80100000
    # addi r3,r3,1; mullw r4,r3,r3; cmpwi r3,10; blt start; divw r5,r4,r3; blr
    WORDS = dict(zip(range(START, START + 24, 4), (0x38630001, 0x7c8319d6, 0x2c03000a, 0x4180fff4, 0x7ca41bd6, 0x4e800020)))

    def text(self, charged):
        class Words:
            word = staticmethod(self.WORDS.__getitem__)

        saved = emit_module.CHARGED
        emit_module.CHARGED = charged
        try:
            return emit_function(Words, self.START, set(self.WORDS), {self.START})[0]
        finally:
            emit_module.CHARGED = saved

    def test_each_run_of_instructions_is_charged_before_control_leaves_it(self):
        lines = self.text(True).split("\n")
        # The loop's four instructions, a multiply costing 5: charged before the branch back,
        # whose check then only looks at the count.
        back = next(i for i, line in enumerate(lines) if "POLL(); goto" in line)
        self.assertEqual(lines[back - 1], "interrupt_budget -= 8;")
        # The divide costs 40, and the return 1.
        self.assertEqual(lines[-3], "interrupt_budget -= 41;")
        self.assertIn("return;", lines[-2])
        self.assertEqual(sum("interrupt_budget" in line for line in lines), 2)

    def test_a_title_that_isnt_charged_is_written_as_before(self):
        plain = self.text(False)
        self.assertNotIn("interrupt_budget", plain)
        charged = "\n".join(line for line in self.text(True).split("\n") if not line.startswith("interrupt_budget -= "))
        self.assertEqual(plain, charged)

    def test_a_replaced_function_is_charged_one_pass_over_the_programs_own(self):
        start = self.START
        REPLACED[start] = ("made up", "stand_in();")
        saved = emit_module.CHARGED
        try:
            class Words:
                word = staticmethod(self.WORDS.__getitem__)

            emit_module.CHARGED = True
            text, _, _ = emit_function(Words, start, set(self.WORDS), {start})
            self.assertIn("interrupt_budget -= 49; stand_in();", text)
            emit_module.CHARGED = False
            text, _, _ = emit_function(Words, start, set(self.WORDS), {start})
            self.assertNotIn("interrupt_budget", text)
        finally:
            emit_module.CHARGED = saved
            del REPLACED[start]

    def test_costs_are_dolphins(self):
        self.assertEqual([emit_module.cycles(name) for name in ("addi", "mulli", "mullw", "lmw", "fdivs", "fdiv", "divwu", None)],
                         [1, 3, 5, 11, 17, 31, 40, 1])


if __name__ == "__main__":
    unittest.main()
