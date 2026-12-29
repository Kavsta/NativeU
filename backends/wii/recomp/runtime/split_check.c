// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// Dev-only measurement, compiled only with -DWII_RECOMP_SPLIT_CHECK: runs whole pictures of a title's main thread under
// the interpreter and writes down every guest memory word each part of them read or wrote. tools/split_report.py turns
// the record into conflicts between parts.
//
// Nothing is rebuilt or patched in the title. The anchor is a function its main loop reaches through dispatch once a
// picture; when it's time, the anchor's slot runs this file's loop in place of the translated function, and that loop
// keeps going after the anchor returns, through the rest of the main loop and back to the anchor, for as many pictures
// as asked. It then returns from an anchor call exactly as the translated function would have.
//
// The interpreter's own instruction code does the work (interpret_instruction); this file only follows branches, keeps
// a call stack, and logs. A picture is cut into slices: a slice ends whenever the set of open marks changes. A mark is
// a function (`func`) or a call site (`call`, by its return address) named in the settings, open from the call to the
// return. So any part made of marks is a run of slices, and what it read from outside itself is worked out later.
//
// For each word a slice touches: which bytes it read, which of those it hadn't written first ("exposed"), which it
// wrote, the word's value before and after, and the first reader's and last writer's address. Guest code that other
// guest threads run stays translated and isn't seen; an interrupt handler taken inside a picture is interpreted too,
// in slices of its own.
//
// Settings file, one per line: anchor <hex>, native <hex> (run the title's own translation: context switches), func
// <hex>, call <hex return address>, burst <seconds after the first anchor call> <pictures>, out <path>, dump (all guest
// memory at the end of the first picture of each burst), and handlers off (interrupt handlers stay translated and
// unseen: logging makes a picture slow, so hundreds of audio interrupts land in one and most of the record is theirs).
#ifdef WII_RECOMP_SPLIT_CHECK
#include <stdio.h>
#include <stdlib.h>

#include "interp.h"
#include "modules.h"
#include "split_check.h"

#define MAX_LIST 256
#define MAX_DEPTH 512
#define MAX_MARKS 64
#define MAX_RUNS 64
#define MAX_BURSTS 16
#define EXCEPTION_TABLE 0x80003000u
#define EXCEPTION_EXTERNAL 4
#define EXCEPTION_DECREMENTER 8
#define PIPE_START 0xcc008000u
#define PIPE_BYTES 0x1000u
#define SPR_DMA_HIGH 922
#define SPR_DMA_LOW 923
#define TICKS_A_SECOND 60750000ull

enum { REC_SLICE = 1, REC_WORDS, REC_FUNCTIONS, REC_PIPE, REC_EVENTS, REC_MEMORY, REC_END };
enum { EVENT_HW_READ = 1, EVENT_HW_WRITE, EVENT_NATIVE, EVENT_SYSCALL, EVENT_MSR_OFF, EVENT_MSR_ON, EVENT_SPR_WRITE,
       EVENT_FPSCR_WRITE, EVENT_TIME_READ };
enum { MARK_FUNC = 1, MARK_CALL, MARK_INTERRUPT };

typedef struct { uint32_t kind, at, target, object, instance; } Mark;
typedef struct { uint32_t address; uint8_t exposed, read, written, pad; uint32_t before, after, reader, writer; } Word;
typedef struct { uint32_t function, calls, instructions; } FunctionRow;
typedef struct { uint32_t kind, pc, address, value; } Event;
typedef struct { uint32_t back, function; int marks; } Frame;
typedef struct {
  uint32_t entry_link;
  int depth, marks, is_interrupt, used;
  Frame frames[MAX_DEPTH];
  Mark open[MAX_MARKS];
} Run;

typedef struct { uint32_t at[MAX_LIST]; int count; } List;
static List natives, functions, calls;
static uint32_t anchor;
static GuestFunction anchor_translated, native_external, native_decrementer;
static struct { double after; int pictures; } bursts[MAX_BURSTS];
static int burst_count, next_burst, dump_wanted, handlers_wanted = 1;
static FILE *out;

static Run runs[MAX_RUNS];
static Run *current;  // Whose slice is open.
static uint32_t slice_number, picture, last_picture, instance_count;

// The open slice. pages maps a guest word to its row, and is only valid where the page's slice is this one.
typedef struct { uint32_t slice, row[1024]; } Page;
static Page *pages[1u << 18];
static Word *words;
static uint32_t word_count, word_room;
#define FUNCTION_SLOTS 4096u
static FunctionRow function_rows[FUNCTION_SLOTS];
static uint32_t function_used;
static uint8_t *pipe_bytes;
static uint32_t pipe_count, pipe_room;
static Event *events;
static uint32_t event_count, event_room;
static uint32_t slice_instructions, slice_stack, slice_lowest_stack;

static void *grow(void *data, uint32_t *room, uint32_t wanted, size_t size) {
  if (wanted <= *room) return data;
  while (*room < wanted) *room = *room ? *room * 2 : 4096;
  data = realloc(data, *room * size);
  if (!data) { fprintf(stderr, "split check: out of memory\n"); exit(1); }
  return data;
}

static void put(const void *data, size_t bytes) {
  if (fwrite(data, 1, bytes, out) != bytes) { fprintf(stderr, "split check: can't write the record\n"); exit(1); }
}
static void put_header(uint32_t kind, uint32_t count) {
  uint32_t header[3] = {kind, slice_number, count};
  put(header, sizeof header);
}

static int listed(const List *list, uint32_t address) {
  for (int i = 0; i < list->count; i++) if (list->at[i] == address) return 1;
  return 0;
}

static Word *word_at(uint32_t address) {
  uint32_t physical = address & 0x3ffffffcu;
  Page **slot = &pages[physical >> 12];
  if (!*slot) *slot = calloc(1, sizeof(Page));
  Page *page = *slot;
  if (!page) { fprintf(stderr, "split check: out of memory\n"); exit(1); }
  if (page->slice != slice_number) {
    memset(page->row, 0, sizeof page->row);
    page->slice = slice_number;
  }
  uint32_t *row = &page->row[(physical >> 2) & 1023];
  if (!*row) {
    words = grow(words, &word_room, word_count + 1, sizeof *words);
    words[word_count] = (Word){.address = physical, .before = rd32(physical | 0x80000000u)};
    *row = ++word_count;
  }
  return &words[*row - 1];
}

static void event(uint32_t kind, uint32_t pc, uint32_t address, uint32_t value) {
  events = grow(events, &event_room, event_count + 1, sizeof *events);
  events[event_count++] = (Event){kind, pc, address, value};
}

static void note_access(uint32_t pc, uint32_t address, uint32_t bytes, int writes) {
  while (bytes) {
    uint32_t lane = address & 3, here = 4 - lane < bytes ? 4 - lane : bytes;
    uint8_t mask = (uint8_t)(((1u << here) - 1) << lane);  // Bit n is the word's byte n, the first being its top.
    Word *word = word_at(address);
    if (writes) {
      word->written |= mask;
      word->writer = pc;
    } else {
      uint8_t exposed = mask & (uint8_t)~word->written;
      if (exposed && !word->exposed) word->reader = pc;
      word->exposed |= exposed;
      word->read |= mask;
    }
    address += here;
    bytes -= here;
  }
}

static FunctionRow *function_row(uint32_t function) {
  uint32_t at = (function >> 2) * 2654435761u >> 20;
  while (function_rows[at].function && function_rows[at].function != function) at = (at + 1) & (FUNCTION_SLOTS - 1);
  if (!function_rows[at].function) {
    if (++function_used > FUNCTION_SLOTS - 8) { fprintf(stderr, "split check: too many functions in a slice\n"); exit(1); }
    function_rows[at].function = function;
  }
  return &function_rows[at];
}

static void slice_open(Run *run) {
  current = run;
  slice_number++;
  slice_stack = slice_lowest_stack = cpu.r[1];
}

static void slice_close(void) {
  if (!current) return;
  Run *run = current;
  current = 0;
  if (!slice_instructions && !word_count) return;
  put_header(REC_SLICE, (uint32_t)run->marks);
  uint32_t head[5] = {picture, slice_instructions, slice_stack, slice_lowest_stack, (uint32_t)run->is_interrupt};
  put(head, sizeof head);
  put(run->open, sizeof(Mark) * (size_t)run->marks);
  for (uint32_t i = 0; i < word_count; i++) words[i].after = rd32(words[i].address | 0x80000000u);
  put_header(REC_WORDS, word_count);
  put(words, sizeof(Word) * word_count);
  uint32_t used = 0;
  for (uint32_t i = 0; i < FUNCTION_SLOTS; i++) used += function_rows[i].function != 0;
  put_header(REC_FUNCTIONS, used);
  for (uint32_t i = 0; i < FUNCTION_SLOTS; i++) if (function_rows[i].function) put(&function_rows[i], sizeof(FunctionRow));
  put_header(REC_PIPE, pipe_count);
  put(pipe_bytes, pipe_count);
  put_header(REC_EVENTS, event_count);
  put(events, sizeof(Event) * event_count);
  memset(function_rows, 0, sizeof function_rows);
  word_count = pipe_count = event_count = slice_instructions = function_used = 0;
}

static void slice_next(Run *run) {
  slice_close();
  slice_open(run);
}

static void dump_memory(void) {
  static const uint32_t parts[][2] = {{0x80000000u, MEM1_SIZE}, {0x90000000u, MEM2_SIZE}};
  for (int i = 0; i < 2; i++) {
    put_header(REC_MEMORY, parts[i][1]);
    uint32_t start[2] = {parts[i][0], picture};
    put(start, sizeof start);
    put(host(parts[i][0]), parts[i][1]);
  }
}

static inline int primary_of(uint32_t word) { return (int)(word >> 26); }
static inline int d_of(uint32_t word) { return (word >> 21) & 31; }
static inline int a_of(uint32_t word) { return (word >> 16) & 31; }
static inline int b_of(uint32_t word) { return (word >> 11) & 31; }
static inline uint32_t zero_or(int a) { return a ? cpu.r[a] : 0; }

static int quantized_bytes(int gqr, int w, int store) {
  uint32_t q = cpu.spr[912 + gqr];
  return ps_bytes(store ? q & 7 : (q >> 16) & 7) * (w ? 1 : 2);
}

int split_check_accesses(uint32_t word, SplitAccess *list, int *writes) {
  int primary = primary_of(word), a = a_of(word), b = b_of(word);
  uint32_t displaced = zero_or(a) + (uint32_t)(int32_t)(int16_t)word, indexed = zero_or(a) + cpu.r[b];
  uint32_t address = displaced, bytes;
  *writes = 0;
  switch (primary) {
    case 32: case 33: case 48: case 49: bytes = 4; break;
    case 34: case 35: bytes = 1; break;
    case 40: case 41: case 42: case 43: bytes = 2; break;
    case 50: case 51: bytes = 8; break;
    case 36: case 37: case 52: case 53: bytes = 4; *writes = 1; break;
    case 38: case 39: bytes = 1; *writes = 1; break;
    case 44: case 45: bytes = 2; *writes = 1; break;
    case 54: case 55: bytes = 8; *writes = 1; break;
    case 46: case 47: bytes = (uint32_t)(32 - d_of(word)) * 4; *writes = primary == 47; break;
    case 56: case 57: case 60: case 61:
      address = zero_or(a) + (uint32_t)((int32_t)(word << 20) >> 20);
      *writes = primary >= 60;
      bytes = (uint32_t)quantized_bytes((word >> 12) & 7, (word >> 15) & 1, *writes);
      break;
    case 4: {
      int extended = (word >> 1) & 0x3ff, low = extended & 0x3f;
      address = indexed;
      if (extended == 1014) { address &= ~31u; bytes = 32; *writes = 1; break; }
      if (low != 6 && low != 7 && low != 38 && low != 39) return 0;
      *writes = low & 1;
      bytes = (uint32_t)quantized_bytes((word >> 7) & 7, (word >> 10) & 1, *writes);
      break;
    }
    case 31:
      address = indexed;
      switch ((word >> 1) & 0x3ff) {
        case 23: case 55: case 20: case 310: case 534: case 535: case 567: bytes = 4; break;
        case 87: case 119: bytes = 1; break;
        case 279: case 311: case 343: case 375: case 790: bytes = 2; break;
        case 599: case 631: bytes = 8; break;
        case 151: case 183: case 150: case 438: case 662: case 663: case 695: case 983: bytes = 4; *writes = 1; break;
        case 215: case 247: bytes = 1; *writes = 1; break;
        case 407: case 439: case 918: bytes = 2; *writes = 1; break;
        case 727: case 759: bytes = 8; *writes = 1; break;
        case 597: address = zero_or(a); bytes = b ? (uint32_t)b : 32; break;
        case 725: address = zero_or(a); bytes = b ? (uint32_t)b : 32; *writes = 1; break;
        case 533: bytes = cpu.xer_string & 0xff; break;
        case 661: bytes = cpu.xer_string & 0xff; *writes = 1; break;
        case 1014: address &= ~31u; bytes = 32; *writes = 1; break;
        default: return 0;
      }
      break;
    default: return 0;
  }
  *list = (SplitAccess){address, bytes};
  return bytes != 0;
}

// The bytes a store is about to send to the pipe, in order.
static uint32_t stored_bytes(uint32_t word, uint8_t *to) {
  int primary = primary_of(word), d = d_of(word), extended = primary == 31 ? (int)((word >> 1) & 0x3ff) : -1;
  uint64_t value;
  uint32_t bytes;
  if (primary == 36 || primary == 37 || extended == 151 || extended == 183) value = cpu.r[d], bytes = 4;
  else if (primary == 38 || primary == 39 || extended == 215 || extended == 247) value = cpu.r[d], bytes = 1;
  else if (primary == 44 || primary == 45 || extended == 407 || extended == 439) value = cpu.r[d], bytes = 2;
  else if (primary == 52 || primary == 53 || extended == 663 || extended == 695) value = double_to_single(cpu.f[d]), bytes = 4;
  else if (primary == 54 || primary == 55 || extended == 727 || extended == 759) value = double_bits(cpu.f[d]), bytes = 8;
  else if (primary == 60 || primary == 61) {
    // Quantized: through the real conversion, into the locked cache, whose bytes are put back.
    uint8_t kept[8], *scratch = host(LOCKED_CACHE_START);
    int w = (word >> 15) & 1, gqr = (word >> 12) & 7;
    bytes = (uint32_t)quantized_bytes(gqr, w, 1);
    memcpy(kept, scratch, 8);
    ps_store(LOCKED_CACHE_START, w, gqr, d);
    memcpy(to, scratch, bytes);
    memcpy(scratch, kept, 8);
    return bytes;
  } else {
    fprintf(stderr, "split check: a store to the pipe it can't read, %08x\n", word);
    exit(1);
  }
  for (uint32_t i = 0; i < bytes; i++) to[i] = (uint8_t)(value >> (8 * (bytes - 1 - i)));
  return bytes;
}

// The locked cache's transfers, which a store to a special register starts (hardware.c does them).
static void note_transfer(uint32_t pc, uint32_t low) {
  uint32_t high = cpu.spr[SPR_DMA_HIGH], lines = (high & 0x1f) << 2 | ((low >> 2) & 3), load = low & 0x10;
  if (!(low & 2)) return;
  uint32_t memory = (high & ~0x1fu) | 0x80000000u, cache = low & ~0x1fu, bytes = (lines ? lines : 128) * 32;
  for (uint32_t i = 0; i < bytes; i += 32) {
    note_access(pc, load ? memory + i : cache + i, 32, 0);
    note_access(pc, load ? cache + i : memory + i, 32, 1);
  }
}

static void note_instruction(uint32_t pc, uint32_t word) {
  SplitAccess access;
  int writes;
  if (split_check_accesses(word, &access, &writes)) {
    if (!is_hardware(access.address)) {
      if (host(access.address)) note_access(pc, access.address, access.bytes, writes);
      return;
    }
    if (writes && access.address - PIPE_START < PIPE_BYTES) {
      pipe_bytes = grow(pipe_bytes, &pipe_room, pipe_count + 8, 1);
      pipe_count += stored_bytes(word, pipe_bytes + pipe_count);
      return;
    }
    event(writes ? EVENT_HW_WRITE : EVENT_HW_READ, pc, access.address, writes ? cpu.r[d_of(word)] : 0);
    return;
  }
  if (primary_of(word) == 31) {
    int extended = (word >> 1) & 0x3ff, spr = a_of(word) | b_of(word) << 5;
    if (extended == 146) event(cpu.r[d_of(word)] & 0x8000u ? EVENT_MSR_ON : EVENT_MSR_OFF, pc, 0, cpu.msr);
    else if (extended == 467 && spr != 1 && spr != 8 && spr != 9) {
      event(EVENT_SPR_WRITE, pc, (uint32_t)spr, cpu.r[d_of(word)]);
      if (spr == SPR_DMA_LOW) note_transfer(pc, cpu.r[d_of(word)]);
    }
    else if (extended == 371) event(EVENT_TIME_READ, pc, 0, 0);
  } else if (primary_of(word) == 63) {
    int extended = (word >> 1) & 0x3ff;
    if (extended == 38 || extended == 70 || extended == 134 || extended == 711) event(EVENT_FPSCR_WRITE, pc, 0, cpu.fpscr);
  }
}

static void mark_push(Run *run, uint32_t kind, uint32_t at, uint32_t target) {
  slice_close();  // While the marks it ran under are still the ones open.
  if (run->marks == MAX_MARKS) { fprintf(stderr, "split check: too many marks open\n"); exit(1); }
  run->open[run->marks++] = (Mark){kind, at, target, cpu.r[3], ++instance_count};
}

// Another run, or a guest thread with none, had the processor: what follows is a slice of this run again.
static inline void back_to(Run *run) {
  if (current != run) slice_next(run);
}

static void poll(Run *run) {
  POLL();
  back_to(run);
}

static void enter_function(Run *run, uint32_t target, uint32_t back) {
  if (run->depth == MAX_DEPTH) { fprintf(stderr, "split check: calls too deep at %08x\n", target); exit(1); }
  run->frames[run->depth++] = (Frame){back, target, run->marks};
  if (listed(&calls, back)) mark_push(run, MARK_CALL, back, target);
  if (listed(&functions, target)) mark_push(run, MARK_FUNC, target, target);
  if (!current) slice_open(run);
  function_row(target)->calls++;
}

static void leave_functions(Run *run, int depth) {
  int marks = run->frames[depth].marks;
  run->depth = depth;
  if (marks != run->marks) {
    slice_close();  // While the marks it ran under are still open.
    run->marks = marks;
    slice_open(run);
  }
}

static int branch_goes(uint32_t word) {
  int bo = d_of(word), counter = 1, condition = 1;
  if (!(bo & 4)) {
    cpu.ctr--;
    counter = (cpu.ctr == 0) == ((bo & 2) != 0);
  }
  if (!(bo & 16)) condition = cr_bit(a_of(word)) == ((bo & 8) != 0);
  return counter && condition;
}

// The anchor was called again: the picture before it ran from its own anchor call to here.
static void new_picture(Run *run) {
  slice_close();
  if (dump_wanted == 1) dump_memory(), dump_wanted = 2;
  picture++;
  slice_open(run);
}

// Runs from `pc` until the last picture's anchor call returns. An interrupt handler's run never returns: it ends by
// loading a context.
static void follow(Run *run, uint32_t pc) {
  for (;;) {
    if (!host(pc) || pc & 3) { fprintf(stderr, "split check: no code at %08x (return address %08x)\n", pc, cpu.lr); exit(4); }
    uint32_t word = rd32(pc), next = pc + 4, target = 0;
    int is_call = 0, is_return = 0;
    slice_instructions++;
    if (cpu.r[1] < slice_lowest_stack) slice_lowest_stack = cpu.r[1];
    function_row(run->depth ? run->frames[run->depth - 1].function : 1)->instructions++;
    switch (word >> 26) {
      case 17:
        event(EVENT_SYSCALL, pc, 0, 0);
        system_call(pc);
        back_to(run);
        pc = next;
        continue;
      case 18:
        target = (uint32_t)((int32_t)(word << 6) >> 6) & ~3u;
        if (!(word & 2)) target += pc;
        is_call = word & 1;
        break;
      case 16:
        target = (uint32_t)(int32_t)(int16_t)(word & 0xfffc);
        if (!(word & 2)) target += pc;
        if (!branch_goes(word)) { pc = next; continue; }
        is_call = word & 1;
        break;
      case 19: {
        int extended = (word >> 1) & 0x3ff;
        if (extended == 16 || extended == 528) {
          if (!branch_goes(word)) { pc = next; continue; }
          target = (extended == 16 ? cpu.lr : cpu.ctr) & ~3u;
          is_call = word & 1;
          is_return = extended == 16 && !is_call;
          break;
        }
        if (extended == 50) {
          cpu.msr = cpu.spr[27];
          target = cpu.spr[26] & ~3u;
          break;
        }
        interpret_instruction(pc, word);
        pc = next;
        continue;
      }
      default:
        note_instruction(pc, word);
        interpret_instruction(pc, word);
        back_to(run);  // mtmsr may have taken an interrupt.
        pc = next;
        continue;
    }

    if (is_call) {
      cpu.lr = next;
      if (target == next) { pc = next; continue; }  // Only reads the link register.
    }
    if (is_return) {
      int depth = run->depth;
      while (depth > 0 && run->frames[depth - 1].back != target) depth--;
      if (depth > 0) {
        leave_functions(run, depth - 1);
        // The last picture ends as its anchor call returns, back in the translated caller.
        if (depth == 1 && target == run->entry_link && picture == last_picture) return;
        pc = target;
        continue;
      }
    }
    if (listed(&natives, target)) {
      event(EVENT_NATIVE, pc, target, cpu.r[3]);
      if (run->is_interrupt) run->used = 0;  // Loading a context abandons this run.
      GuestFunction translated = translated_at(target);
      if (!translated) { fprintf(stderr, "split check: %08x has no translation to run\n", target); exit(1); }
      translated();
      run->used = 1;
      back_to(run);
      if (!is_call) {  // A tail call: it returned to whoever called this function.
        pc = cpu.lr & ~3u;
        int depth = run->depth;
        while (depth > 0 && run->frames[depth - 1].back != pc) depth--;
        if (depth > 0) leave_functions(run, depth - 1);
        if (depth == 1 && pc == run->entry_link && picture == last_picture) return;
        continue;
      }
      pc = cpu.lr & ~3u;  // Not `next`: a context saved here returns twice, and only the guest's state is kept.
      continue;
    }
    if (is_call) {
      if (!run->is_interrupt && target == anchor) new_picture(run);
      enter_function(run, target, next);
      poll(run);
    } else if (target <= pc) {
      poll(run);
    }
    if (!is_call && run->depth && target != run->frames[run->depth - 1].function && translated_at(target)) {
      // A function reached by a jump. Its mark stays open until the frame it shares returns.
      run->frames[run->depth - 1].function = target;
      if (listed(&functions, target)) {
        mark_push(run, MARK_FUNC, target, target);
        slice_open(run);
      }
      function_row(target)->calls++;
    }
    pc = target;
  }
}

static void interrupt_taken(uint32_t address) {
  int at = 1;
  while (at < MAX_RUNS && runs[at].used) at++;
  if (at == MAX_RUNS) { fprintf(stderr, "split check: too many interrupt handlers left open\n"); exit(1); }
  Run *run = &runs[at];
  slice_close();  // First: the slice open may be this run's own, left by a handler that loaded a context.
  run->used = 1, run->is_interrupt = 1, run->depth = run->marks = 0, run->entry_link = 0;
  run->open[run->marks++] = (Mark){MARK_INTERRUPT, address, address, cpu.r[3], ++instance_count};
  slice_open(run);
  run->frames[run->depth++] = (Frame){1, address, 1};
  function_row(address)->calls++;
  follow(run, address);
}
static uint32_t external_handler, decrementer_handler;
static void external_taken(void) { interrupt_taken(external_handler); }
static void decrementer_taken(void) { interrupt_taken(decrementer_handler); }

static void handlers_take(void) {
  native_external = native_decrementer = 0;
  if (!handlers_wanted) return;
  external_handler = rd32(EXCEPTION_TABLE + EXCEPTION_EXTERNAL * 4);
  decrementer_handler = rd32(EXCEPTION_TABLE + EXCEPTION_DECREMENTER * 4);
  native_external = external_handler ? translated_at(external_handler) : 0;
  if (native_external) dispatch_register(external_handler, external_taken);
  if (decrementer_handler && decrementer_handler != external_handler) {
    native_decrementer = translated_at(decrementer_handler);
    if (native_decrementer) dispatch_register(decrementer_handler, decrementer_taken);
  }
}

static void handlers_give_back(void) {
  if (native_external) dispatch_register(external_handler, native_external);
  if (native_decrementer) dispatch_register(decrementer_handler, native_decrementer);
}

static void anchor_reached(void) {
  static uint64_t first;
  uint64_t now = time_base();
  if (!first) first = now;
  if (next_burst >= burst_count || (double)(now - first) < bursts[next_burst].after * TICKS_A_SECOND) {
    anchor_translated();
    return;
  }
  int pictures = bursts[next_burst++].pictures, dumped = dump_wanted;
  fprintf(stderr, "split check: burst %d, %d pictures\n", next_burst, pictures);
  dispatch_register(anchor, anchor_translated);
  handlers_take();
  Run *run = &runs[0];
  memset(run, 0, sizeof *run);
  run->used = 1;
  run->entry_link = cpu.lr & ~3u;
  last_picture = picture + (uint32_t)pictures;
  picture++;
  enter_function(run, anchor, run->entry_link);
  follow(run, anchor);
  slice_close();
  if (dump_wanted == 1) dump_memory();
  dump_wanted = dumped;
  handlers_give_back();
  if (next_burst < burst_count) {
    dispatch_register(anchor, anchor_reached);
  } else {
    put_header(REC_END, 0);
  }
  fflush(out);
  fprintf(stderr, "split check: burst %d done, %u slices\n", next_burst, slice_number);
}

static void add(List *list, uint32_t address) {
  if (list->count == MAX_LIST) { fprintf(stderr, "split check: too many addresses in the settings\n"); exit(1); }
  list->at[list->count++] = address;
}

void split_check_arm(void) {
  const char *path = getenv("WII_RECOMP_SPLIT_CHECK");
  if (!path) return;
  FILE *settings = fopen(path, "r");
  if (!settings) { perror(path); exit(1); }
  char line[1100], name[1024];
  while (fgets(line, sizeof line, settings)) {
    uint32_t address;
    double after;
    int pictures;
    if (line[0] == '#' || line[0] == '\n') continue;
    if (sscanf(line, "anchor %x", &address) == 1) anchor = address;
    else if (sscanf(line, "native %x", &address) == 1) add(&natives, address);
    else if (sscanf(line, "func %x", &address) == 1) add(&functions, address);
    else if (sscanf(line, "call %x", &address) == 1) add(&calls, address);
    else if (sscanf(line, "burst %lf %d", &after, &pictures) == 2 && pictures > 0 && burst_count < MAX_BURSTS) {
      bursts[burst_count].after = after;
      bursts[burst_count++].pictures = pictures;
    } else if (sscanf(line, "out %1023s", name) == 1) out = fopen(name, "wb");
    else if (!strncmp(line, "dump", 4)) dump_wanted = 1;
    else if (!strncmp(line, "handlers off", 12)) handlers_wanted = 0;
    else { fprintf(stderr, "split check: can't read the setting: %s", line); exit(1); }
  }
  fclose(settings);
  anchor_translated = anchor ? translated_at(anchor) : 0;
  if (!anchor_translated || !out || !burst_count) { fprintf(stderr, "split check: needs an anchor, an out file and a burst\n"); exit(1); }
  dispatch_register(anchor, anchor_reached);
  fprintf(stderr, "split check: on, anchor %08x, %d bursts\n", anchor, burst_count);
}
#endif
