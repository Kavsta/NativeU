// The AX mix worker (ax.c, WII_RECOMP_MIX_WORKER=1) beside the game's interrupts, with the real hardware.c, ios.c,
// dsp.c and ax.c. Only the game's thread may touch the interrupt causes and the mail queue: they are plain
// variables, changed by read, change, write. A worker raising the audio processor's interrupt itself could undo a
// change the game's thread made at that moment. An IPC reply's interrupt lost so never comes back (ios.c raises it
// once a reply and holds the next replies until the game takes this one), and with it goes everything the game asks
// of IOS, its Bluetooth reads first.
//   program              the worker finishes a list: nothing reaches the game until its own thread collects it, then
//                        the same mails and interrupts, in the same order, as without the worker.
//   program stress <n> [ms]   n lists while the game's thread sends IPC requests and takes their interrupts. The
//                        sound is started again after `ms` without an answer (500), so a run goes on past its loss.
#include "../../recomp/runtime/hardware.c"
#include "../../recomp/runtime/timeline.c"
#include "../harness.h"
#include "../../recomp/runtime/dsp_lle.h"
#include "../../recomp/runtime/dsp_record.h"
#include <string.h>
#include <time.h>

static uint64_t made_up_now;  // 0: the host's clock.
uint64_t time_base(void) {
  if (made_up_now) return made_up_now;
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (uint64_t)now.tv_sec * 60750000ull + (uint64_t)now.tv_nsec * 243 / 4000;
}
void console_update_drive(void) {}
void console_eject(void) {}
int drive_has_disc(void) { return 1; }
int audio_dma_read(uint32_t a, int n, uint32_t *v) { return 0; }
int audio_dma_write(uint32_t a, uint32_t v, int n) { return 0; }
void audio_dma_reset(void) {}
int si_read(uint32_t a, uint32_t *v) { return 0; }
int si_write(uint32_t a, uint32_t v) { return 0; }
int di_read(uint32_t a, uint32_t *v) { return 0; }
int di_write(uint32_t a, uint32_t v) { return 0; }
void di_start(void) {}
void exi_start(void) {}
int gamecube_mode;
int exi_read(uint32_t a, uint32_t *v) { return 0; }
int exi_write(uint32_t a, uint32_t v) { return 0; }
int graphics_read(uint32_t a, uint32_t *v) { return 0; }
int graphics_write(uint32_t a, uint32_t v, int n) { return 0; }
void graphics_pipe_write(uint32_t v, int n) {}
int gx_linear_active;
void gx_linear_settle(int leave) {}
void graphics_retrace(double field_rate) {}
int vi_read(uint32_t a, uint32_t *v) { return 0; }
void vi_timing_changed(void) {}
int gx_efb_read(uint32_t a, int n, uint32_t *v) { return 0; }
int gx_efb_write(uint32_t a, uint32_t v, int n) { return 0; }
int gx_efb_pokes_waiting;
void gx_efb_send_pokes(void) {}
void stm_reset_button(void) {}
void stm_power_button(void) {}
int stm_listening(void) { return 0; }
void stage_add(int stage, uint64_t ticks) {}
int console_setting(const char *name, char *out, size_t limit) { return 0; }
static _Atomic int gaps;
void gap_hit(const char *id, uint32_t detail) { gaps++; }
void gap_note(const char *id, uint32_t detail) { gaps++; }
// ios.c's devices: one, which answers at once.
int ios_find_device(const char *path) { return 0; }
const char *ios_device_name(int device) { return "?"; }
int ios_device_request(int device, uint32_t command, uint32_t request) { return 0; }
void ios_device_closed(int device) {}
void ios_trace(const char *device, uint32_t command, uint32_t request, int result) {}
int ios_trace_all(void) { return 0; }
int files_open(const char *path, uint32_t mode) { return -1; }
void files_close(int id) {}
int files_request(int id, uint32_t command, uint32_t request) { return 0; }
const char *files_name(int id) { return "?"; }
// dsp.c's interpreter and recorder, which AX never needs.
DspLle dsp_lle;
const unsigned char data_dsp_rom[1], data_dsp_coef[4096];
int dsp_lle_start(const uint8_t *rom, const uint8_t *coef) { return 0; }
int dsp_lle_run(int cycles) { return 0; }
int dsp_lle_halted(void) { return 1; }
void dsp_lle_boot(uint32_t a, uint32_t n, uint16_t d, uint16_t pc) {}
uint16_t dsp_lle_mailbox_read_high(int cpu) { return 0; }
uint16_t dsp_lle_mailbox_read_low(int cpu) { return 0; }
void dsp_lle_mailbox_write_high(int cpu, uint16_t v) {}
void dsp_lle_mailbox_write_low(int cpu, uint16_t v) {}
uint16_t dsp_lle_control_write(uint16_t v) { return 0; }
uint16_t dsp_lle_control_read(void) { return 0; }
uint32_t dsp_lle_mailbox_peek(int cpu) { return 0; }
int dsp_recording;
void dsp_record_start(void) {}
void dsp_record_update(uint64_t now) {}
void dsp_record_run(uint32_t cycles) {}
void dsp_record_cpu_write(int high, uint16_t value) {}
void dsp_record_read_low(int cpu, uint32_t mail) {}
void dsp_record_control(uint16_t value) {}
static void nothing_start(void) {}
static void nothing_mail(uint32_t mail) {}
const DspProgram zelda_program = {"none", nothing_start, nothing_mail, nothing_start};

void ax_worker_report(uint64_t *lists, uint64_t *waits);

enum { TO_DSP = 0xcc005000u, FROM_DSP = 0xcc005004u, IPC_MESSAGE_AT = 0xcd000000u, IPC_CONTROL_AT = 0xcd000004u,
       IPC_FLAGS_AT = 0xcd000030u, LIST = 0x80001000u, ZEROS = 0x80003000u, REQUEST = 0x80010000u };
#define AX_NEWEST 0x347112bau
#define CAUSE_OF(irq) (1u << (irq))

static void start(void) {
  memory_start();
  hardware_start();
  hw_write(PI_MASK, CAUSE_OF(IRQ_DSP) | CAUSE_OF(IRQ_IPC), 4);
  hw_write(DSP_CONTROL, DSP_ENABLES, 2);
  dsp_set_program(AX_NEWEST);
  // Two output commands: each owes a mail.
  static const uint16_t list[] = {0x00, ZEROS >> 16, ZEROS & 0xffff, 0x0b, 0x8000, 0x8000, 0x5000, 0x8000, 0x6000,
                                  0x0b, 0x8000, 0x8000, 0x5000, 0x8000, 0x6000, 0x0e};
  for (uint32_t i = 0; i < sizeof list / 2; i++) wr16(LIST + i * 2, list[i]);
}
static void send_list(void) {
  hw_write(TO_DSP, 0xbabe0010u, 4);
  hw_write(TO_DSP, LIST, 4);
}
// The game's audio interrupt handler: the flag answered, a mail taken (0: none was there).
static uint32_t take_mail(void) {
  hw_write(DSP_CONTROL, DSP_ENABLES | DSP_MAIL_FLAG, 2);
  uint32_t mail = hw_read(FROM_DSP, 4);
  return mail & 0x80000000u ? mail : 0;
}
static int dsp_up(void) { return (hw_read(PI_CAUSE, 4) & CAUSE_OF(IRQ_DSP)) != 0; }

// The worker ends its list while the game's thread looks at nothing: no interrupt, no mail. Then the game's check
// brings the output's mail and its interrupt at once, and the yield with its own as that is read.
static void test_only_the_games_thread_answers(int worker) {
  made_up_now = 1000000;
  start();
  CHECK(dsp_up());
  CHECK_EQ(take_mail(), DSP_MAIL_INIT);
  CHECK(!dsp_up());
  for (int round = 0; round < 3; round++) {
    uint64_t before, lists, waits;
    ax_worker_report(&before, &waits);
    send_list();
    if (worker) {
      do ax_worker_report(&lists, &waits); while (lists == before);
      nanosleep(&(struct timespec){0, 2000000}, 0);  // Past its last store, mostly: nothing may show either way.
      CHECK(!dsp_up());
      CHECK(!(hw_peek(DSP_CONTROL, 2) & DSP_MAIL_FLAG));
      CHECK(!dsp_mail_pending());
      dsp_finish_work();  // The game's thread collects it (the audio frame's boundary), however late the worker is.
    }
    hardware_update(made_up_now);
    CHECK(dsp_up());
    CHECK_EQ(take_mail(), DSP_MAIL_SYNC);
    CHECK(dsp_up());  // The later mails asked for theirs while the first waited: one, as the first is read (dsp.c).
    CHECK_EQ(take_mail(), DSP_MAIL_SYNC);
    CHECK_EQ(take_mail(), DSP_MAIL_YIELD);
    CHECK(!dsp_up());
    CHECK_EQ(take_mail(), 0);  // Each once.
    made_up_now += 60750;
    hardware_update(made_up_now);
    CHECK(!dsp_up());
    CHECK_EQ(take_mail(), 0);
    hw_write(TO_DSP, TASK_CONTINUE, 4);
  }
  // A reset with a list out, still running or done: its mails go with the program, and don't come after the next start.
  for (int ended = 0; ended < 2; ended++) {
    uint64_t before, lists, waits;
    ax_worker_report(&before, &waits);
    send_list();
    if (worker && ended) do ax_worker_report(&lists, &waits); while (lists == before);
    dsp_set_program(AX_NEWEST);
    CHECK(hw_peek(DSP_CONTROL, 2) & DSP_MAIL_FLAG);  // The outputs' interrupt flag stays, as without the worker.
    CHECK_EQ(take_mail(), DSP_MAIL_INIT);
    hardware_update(made_up_now);
    CHECK_EQ(take_mail(), 0);
  }
  send_list();
  hardware_update(made_up_now);
  dsp_finish_work();
  CHECK_EQ(take_mail(), DSP_MAIL_SYNC);
  CHECK_EQ(take_mail(), DSP_MAIL_SYNC);
  CHECK_EQ(take_mail(), DSP_MAIL_YIELD);
  CHECK_EQ(take_mail(), 0);
  CHECK_EQ(gaps, 0);
}

static void stress(int lists, uint64_t patience_ms) {
  start();
  wr32(REQUEST, IOS_OPEN);
  wr32(REQUEST + 12, 0x11000);
  hw_write(IPC_CONTROL_AT, 0x30, 4);
  int done = 0, syncs = 0, lost_ipc = 0, lost_sound = 0, asking = 0;
  uint64_t replies = 0, last_yield = time_base();
  while (done < lists) {
    if (!asking) {  // The game asks IOS for something.
      wr32(REQUEST, 6);
      wr32(REQUEST + 8, 99);  // No such file: answered at once.
      hw_write(IPC_MESSAGE_AT, REQUEST & 0x7fffffffu, 4);
      hw_write(IPC_CONTROL_AT, 0x31, 4);
      asking = 1;
    }
    ipc_update();
    uint32_t ipc = hw_read(IPC_CONTROL_AT, 4), up = hw_read(PI_CAUSE, 4);
    if (ipc & 6) {
      if (!(up & CAUSE_OF(IRQ_IPC))) {  // Answered, but the game will never hear: the next replies wait behind it.
        lost_ipc = 1;
        break;
      }
      hw_write(IPC_CONTROL_AT, 0x30 | (ipc & 2 ? 2 : 4), 4);
      hw_write(IPC_FLAGS_AT, 0x40000000u, 4);
      if (!(ipc & 2)) asking = 0, replies++;
    }
    hardware_update(time_base());
    if (up & CAUSE_OF(IRQ_DSP)) {  // The handler reads every mail there is.
      for (uint32_t mail; (mail = take_mail());) {
        if (mail == DSP_MAIL_INIT) send_list();
        if (mail == DSP_MAIL_SYNC) syncs++;
        if (mail == DSP_MAIL_YIELD) {
          done++;
          last_yield = time_base();
          hw_write(TO_DSP, TASK_CONTINUE, 4);
          send_list();
          break;  // Without the worker its mails are there at once: the next check takes them.
        }
      }
    }
    if (time_base() - last_yield > patience_ms * 60750) {  // The sound's own interrupt or mail lost: starts it again.
      if (++lost_sound * patience_ms > 10000) break;
      last_yield = time_base();
      hw_write(DSP_CONTROL, DSP_ENABLES | DSP_MAIL_FLAG, 2);
      dsp_set_program(AX_NEWEST);
    }
  }
  printf("stress: %d of %d lists, %d output mails, %llu IPC replies, IPC interrupt %s, sound stopped %d times\n", done, lists,
         syncs, (unsigned long long)replies, lost_ipc ? "LOST for good" : "never lost", lost_sound);
  CHECK(!lost_ipc);
  CHECK_EQ(lost_sound, 0);
  CHECK_EQ(done, lists);
  CHECK(syncs == 2 * done || syncs == 2 * done + 2);  // The list out at the end may have sent its two.
}

int main(int count, char **arguments) {
  const char *word = getenv("WII_RECOMP_MIX_WORKER");
  if (count > 2) stress(atoi(arguments[2]), count > 3 ? (uint64_t)atoi(arguments[3]) : 500);
  else test_only_the_games_thread_answers(word && !strcmp(word, "1"));
  ax_worker_stop();
  return finish();
}
