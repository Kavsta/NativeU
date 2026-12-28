#pragma once
// Processor time per frame for the console's busy threads (cpu_log.c, WII_RECOMP_CPU_LOG=1).
enum { CPU_LOG_GAME, CPU_LOG_COMMANDS, CPU_LOG_ROLES };
int cpu_log_wanted(void);
void cpu_log_thread(int role);  // Called by the thread itself, once, as it starts.
void cpu_log_second(unsigned frames);  // Called once a second with the frames shown in it.
// Milliseconds a frame from two readings in seconds, or -1 when either is missing.
double cpu_log_ms_per_frame(double before, double now, unsigned frames);
