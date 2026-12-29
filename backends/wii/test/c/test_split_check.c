// The split check (split_check.c) on a made-up program whose conflicts are known: two sibling functions under one
// anchor, a main loop around it, an interrupt inside the first. test_recomp_split_check.py reads the record it writes.
#include "../harness.h"
#include "dispatch.h"
#include "interp.h"
#include "modules.h"
#include "split_check.h"
#include "title.h"

int interrupt_budget;
int title_counts_work;
static int take_interrupt;
#define PIPE 0xcc008000u
static uint8_t piped[256];
static int piped_count, register_reads;
uint32_t hw_read(uint32_t a, int n) { register_reads++; return 0x1234; }
void hw_write(uint32_t a, uint32_t v, int n) {
  if (a - PIPE < 8) for (int i = n - 1; i >= 0; i--) piped[piped_count++] = (uint8_t)(v >> (8 * i));
}
uint64_t time_base(void) { return 0; }
uint64_t guest_time_base(void) { return 0; }
void guest_time_base_set(int high_half, uint32_t value) {}
void decrementer_set(uint32_t value) {}
uint32_t decrementer_get(void) { return 99; }
#define DMA_FROM 0x80180100u  // One line, to memory, out of the locked cache.
void locked_cache_transfer(void) { for (uint32_t i = 0; i < 32; i += 4) wr32(DMA_FROM + i, 0x1000 + rd32(0x80180080u) + i); }
void graphics_pipe_reset(void) {}
void interrupts_turned_on(void) {}
void system_call(uint32_t address) {}
void trap_taken(uint32_t address) {}
int apploader_bind(uint32_t address) { return 0; }
void console_hand_over(uint32_t address) {}

#define CODE 0x80100000u
#define LOOP CODE
#define ANCHOR (CODE + 0x100)
#define A (CODE + 0x200)
#define B (CODE + 0x300)
#define LOGIC (CODE + 0x400)
#define LEAF (CODE + 0x500)
#define HANDLER (CODE + 0x600)
#define NATIVE_LOAD (CODE + 0x700)
#define NATIVE_ADD (CODE + 0x800)
#define DATA 0x80180000u
#define STACK 0x80200000u

// Words of the shared data, by what the two functions do to them (the report's test names them the same way).
enum { FLOW = 0, ANTI = 4, OUTPUT = 8, RESTORED = 12, OWN_A = 16, BYTES = 20, SCRATCH = 24, BOTH_READ = 28, LOGIC_IN = 32,
       LOGIC_OUT = 36, HANDLED = 40, OWN_B = 44, SAME = 48 };

#define D(op, d, a, i) ((uint32_t)(op) << 26 | (uint32_t)(d) << 21 | (uint32_t)(a) << 16 | ((uint32_t)(i) & 0xffff))
#define LWZ(d, i, a) D(32, d, a, i)
#define LBZ(d, i, a) D(34, d, a, i)
#define STW(d, i, a) D(36, d, a, i)
#define STWU(d, i, a) D(37, d, a, i)
#define STB(d, i, a) D(38, d, a, i)
#define STFS(d, i, a) D(52, d, a, i)
#define PSQ_ST(d, i, a) D(60, d, a, i)
#define ADDI(d, a, i) D(14, d, a, i)
#define LIS(d, i) D(15, d, 0, i)
#define MTSPR(n, d) (0x7c0003a6u | (uint32_t)(d) << 21 | ((n) & 31u) << 16 | ((n) >> 5) << 11)
#define MFLR(d) (0x7c0802a6u | (uint32_t)(d) << 21)
#define MTLR(d) (0x7c0803a6u | (uint32_t)(d) << 21)
#define BLR 0x4e800020u
#define PUSH STWU(1, -16, 1), MFLR(0), STW(0, 20, 1)
#define POP LWZ(0, 20, 1), ADDI(1, 1, 16), MTLR(0), BLR

static uint32_t put_at;
static void put(uint32_t word) { wr32(put_at, word); put_at += 4; }
static void branch(uint32_t to, uint32_t link) { put(0x48000000u | ((to - put_at) & 0x3fffffcu) | link); }
#define PUT(...) do { const uint32_t code[] = {__VA_ARGS__}; for (unsigned i = 0; i < sizeof code / 4; i++) put(code[i]); } while (0)
#define BL(to) branch(to, 1)

static uint32_t leaf_return;
static void write_program(void) {
  put_at = LOOP; BL(ANCHOR); BL(LOGIC); branch(LOOP, 0);
  put_at = ANCHOR; PUT(PUSH); BL(A); BL(B); PUT(POP);
  put_at = A;
  PUT(PUSH, STW(5, 8, 1),
      LWZ(6, LOGIC_IN, 31), ADDI(6, 6, 1), STW(6, FLOW, 31),              // B reads the new value.
      LWZ(7, ANTI, 31),                                                 // B writes it.
      STW(6, OUTPUT, 31),                                               // B writes it too.
      LWZ(8, RESTORED, 31), ADDI(9, 8, 1), STW(9, RESTORED, 31), STW(8, RESTORED, 31),  // As it was.
      STW(6, OWN_A, 31), LWZ(9, OWN_A, 31),
      STB(6, BYTES, 31),                                                // B reads another byte of the word.
      STW(6, SCRATCH, 31), LWZ(9, BOTH_READ, 31),
      LWZ(9, 0x80, 31), ADDI(9, 9, 1), STW(9, 0x80, 31),                // So the line below differs each picture.
      LIS(9, 0x0018), ADDI(9, 9, 0x100), MTSPR(922u, 9), LIS(9, 0xe000), ADDI(9, 9, 6), MTSPR(923u, 9),
      LWZ(9, SAME, 31), STW(9, SAME, 31),                               // Written with the value it had.
      LIS(10, 0xcc01), STB(6, -0x8000, 10), STFS(1, -0x8000, 10), ADDI(10, 10, -0x8000), PSQ_ST(1, 0, 10));
  leaf_return = put_at + 4;
  BL(LEAF); BL(NATIVE_ADD);
  PUT(POP);
  put_at = B;
  PUT(PUSH, STW(5, 8, 1),
      LWZ(6, FLOW, 31), STW(6, ANTI, 31), STW(5, OUTPUT, 31), LWZ(7, RESTORED, 31), LBZ(7, BYTES + 3, 31),
      STW(5, SCRATCH, 31), LWZ(7, SCRATCH, 31),                         // Its own value, not A's.
      LWZ(9, BOTH_READ, 31), LWZ(9, SAME, 31), LWZ(9, 0x100, 31), STW(6, OWN_B, 31), STW(6, LOGIC_OUT, 31),
      LIS(10, 0xcc00), LWZ(9, 0x2000, 10),                              // A hardware register.
      LIS(10, 0xcc01), STB(5, -0x8000, 10), LWZ(0, 20, 1), ADDI(1, 1, 16), MTLR(0));
  branch(LEAF, 0);  // A tail call: LEAF's return is B's.
  put_at = LOGIC; PUT(LWZ(6, LOGIC_OUT, 31), LWZ(7, LOGIC_IN, 31), ADDI(7, 7, 1), STW(7, LOGIC_IN, 31), BLR);
  put_at = LEAF;
  PUT(ADDI(3, 3, 1), BLR);
  put_at = HANDLER; PUT(STW(3, HANDLED, 31)); branch(NATIVE_LOAD, 0);
}

#include <setjmp.h>
static jmp_buf interrupted;
static Cpu before_interrupt;
static int interrupts;
void poll_interrupts(void) {
  interrupt_budget = 0;
  if (!take_interrupt || cpu.lr != leaf_return) return;  // In A's call to LEAF.
  take_interrupt = 0;
  interrupts++;
  before_interrupt = cpu;
  if (!setjmp(interrupted)) dispatch(HANDLER);
  cpu = before_interrupt;
}
static void native_load(void) { longjmp(interrupted, 1); }
static void native_add(void) { cpu.r[3] += 100; }
static int translated_anchor_calls;
static void translated_anchor(void) { translated_anchor_calls++; }
static void never(void) { printf("FAILED: a translated function ran\n"); exit(1); }
static void translated_handler(void) { wr32(DATA + HANDLED, cpu.r[3]); native_load(); }
static const TitleFunction table[] = {{ANCHOR, translated_anchor}, {A, never}, {B, never}, {LOGIC, never}, {LEAF, never},
                                      {HANDLER, translated_handler}, {NATIVE_LOAD, native_load}, {NATIVE_ADD, native_add}};
const Title *title = &(Title){.functions = table, .function_count = 8};

// split_check_accesses against what the instruction does: a byte it writes ends the same over two backgrounds, and a
// byte it reads changes the registers when it's flipped.
#define ARENA 0x80300000u
#define ARENA_BYTES 512u
static uint32_t seed = 1;
static uint32_t any(void) { seed = seed * 1664525u + 1013904223u; return seed >> 3; }

static void check_form(uint32_t word) {
  static uint8_t first[ARENA_BYTES], second[ARENA_BYTES];
  Cpu start = {0};
  for (int i = 0; i < 32; i++) start.r[i] = any(), start.f[i] = (double)(any() & 1023) + 0.5, start.p[i] = 3.25 + i;
  int a = (word >> 16) & 31, b = (word >> 11) & 31, primary = word >> 26, indexed = primary == 31 || primary == 4;
  start.r[a] = ARENA + 128 + (any() & 63);
  if (indexed && b != a) start.r[b] = any() & 31;
  start.xer_string = 1 + any() % 20;
  for (int i = 0; i < 8; i++) start.spr[912 + i] = (4 + any() % 4) << 16 | (4 + any() % 4) | (i & 1 ? 0 : 0x70007);
  if ((word >> 12 & 7) == 0) start.spr[912] = 0;
  uint8_t claimed[ARENA_BYTES] = {0}, found[ARENA_BYTES] = {0};
  SplitAccess access;
  int writes;
  cpu = start;
  if (split_check_accesses(word, &access, &writes)) {
    for (uint32_t i = 0; i < access.bytes; i++) if (access.address + i - ARENA < ARENA_BYTES) claimed[access.address + i - ARENA] = 1;
  } else writes = 0;
  uint8_t *arena = host(ARENA);
  memset(arena, 0xaa, ARENA_BYTES); cpu = start; interpret_instruction(0, word); memcpy(first, arena, ARENA_BYTES);
  memset(arena, 0x55, ARENA_BYTES); cpu = start; interpret_instruction(0, word); memcpy(second, arena, ARENA_BYTES);
  int wrote = 0, same = 1;
  for (uint32_t i = 0; i < ARENA_BYTES; i++) if (first[i] == second[i]) found[i] = 1, wrote = 1;
  if (!wrote) {
    static Cpu plain;
    for (uint32_t i = 0; i < ARENA_BYTES; i++) arena[i] = (uint8_t)(i * 7 + 0x11) & 0x3f;
    cpu = start; interpret_instruction(0, word); plain = cpu;
    for (uint32_t i = 0; i < ARENA_BYTES; i++) {
      arena[i] ^= 0x41;
      cpu = start; interpret_instruction(0, word);
      found[i] = memcmp(&plain, &cpu, sizeof cpu) != 0;
      arena[i] ^= 0x41;
    }
  }
  for (uint32_t i = 0; i < ARENA_BYTES; i++) same &= found[i] == claimed[i];
  if (!same || writes != wrote) {
    printf("FAILED form %08x: claimed %d+%u writes %d, found writes %d:", word, (int)(access.address - ARENA), access.bytes, writes, wrote);
    for (uint32_t i = 0; i < ARENA_BYTES; i++) if (found[i]) printf(" %u", i);
    printf("\n");
    failures++;
  }
}

static void check_forms(void) {
  static const int displaced[] = {32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 60, 61};
  static const int by_register[] = {23, 55, 87, 119, 279, 311, 343, 375, 20, 534, 790, 535, 567, 599, 631, 310, 151, 183, 215, 247, 407, 439,
                                    150, 662, 918, 663, 695, 727, 759, 983, 438, 597, 725, 533, 661, 1014, 266, 444, 54, 86, 982};
  for (int round = 0; round < 40; round++) {
    for (unsigned i = 0; i < sizeof displaced / sizeof *displaced; i++) {
      int op = displaced[i], a = 3 + (int)(any() % 8), d = op == 46 || op == 47 ? 20 + (int)(any() % 12) : 12 + (int)(any() % 8);
      uint32_t offset = any() % 32;
      if (op >= 56) offset |= (any() & 15) << 12;
      check_form(D(op, d, a, offset));
    }
    for (unsigned i = 0; i < sizeof by_register / sizeof *by_register; i++)
      check_form(31u << 26 | 12u << 21 | (3 + any() % 4) << 16 | (7 + any() % 4) << 11 | (uint32_t)by_register[i] << 1 | (by_register[i] == 150));
    static const int quantized[] = {6, 7, 38, 39};
    for (int i = 0; i < 4; i++) check_form(4u << 26 | 12u << 21 | 5u << 16 | 6u << 11 | (any() & 15) << 7 | (uint32_t)quantized[i] << 1);
    check_form(4u << 26 | 5u << 16 | 6u << 11 | 1014u << 1);
  }
}

int main(void) {
  memory_start();
  check_forms();
  memset(&cpu, 0, sizeof cpu);
  write_program();
  wr32(0x80003010u, HANDLER);
  fill_code_slots();
  split_check_arm();
  cpu.r[1] = STACK;
  cpu.r[31] = DATA;
  cpu.r[5] = 0x55;
  cpu.f[1] = 1.0, cpu.p[1] = 2.0;
  wr32(DATA + RESTORED, 7), wr32(DATA + BOTH_READ, 9), wr32(DATA + SAME, 11), wr32(DATA + LOGIC_IN, 100);
  take_interrupt = 1;
  cpu.lr = LOOP + 4;
  dispatch(ANCHOR);
  // Two pictures, ending as the second anchor call returns to its caller.
  CHECK_EQ(interrupts, 1);
  CHECK_EQ(cpu.r[1], STACK);
  CHECK_EQ(cpu.lr, LOOP + 4);
  CHECK_EQ(cpu.r[3], 2 * (100 + 2));
  CHECK_EQ(rd32(DATA + LOGIC_IN), 101);
  CHECK_EQ(rd32(DATA + FLOW), 102);
  CHECK_EQ(piped_count, 2 * (1 + 4 + 8 + 1));
  CHECK_EQ(translated_anchor_calls, 0);
  dispatch(ANCHOR);  // The burst is over: the translated one again.
  CHECK_EQ(translated_anchor_calls, 1);
  CHECK(translated_at(HANDLER) == translated_handler);
  FILE *sent = fopen(getenv("PIPED"), "wb");
  fwrite(piped, 1, (size_t)piped_count, sent);
  fclose(sent);
  return finish();
}
