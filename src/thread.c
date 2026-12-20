#ifdef __linux__
#define _GNU_SOURCE /*sched_setaffinity()*/
#endif
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#ifdef __APPLE__
#include <sys/time.h>
#endif
#include "thread.h"

void pclog(const char *format, ...);
#if defined WIN32 || defined _WIN32 || defined _WIN32
#include <windows.h>
#include <process.h>
void *thread_create(void (*thread_rout)(void *param), void *param) { return (void *)_beginthread(thread_rout, 0, param); }

void thread_kill(void *handle) { TerminateThread(handle, 0); }

void thread_sleep(int t) { Sleep(t); }

/*Windows: high quality of service (no power throttling, which lets the scheduler put a thread on
  an efficiency core), and the CPU sets of the highest efficiency class. The functions are looked
  up, as older Windows lacks them.*/
typedef BOOL(WINAPI *set_thread_information_t)(HANDLE, int, LPVOID, DWORD);
typedef BOOL(WINAPI *get_system_cpu_set_information_t)(void *, ULONG, PULONG, HANDLE, ULONG);
typedef BOOL(WINAPI *set_thread_selected_cpu_sets_t)(HANDLE, const ULONG *, ULONG);

/*The parts of SYSTEM_CPU_SET_INFORMATION read here (winnt.h, Windows 10)*/
typedef struct cpu_set_info_t {
        DWORD Size;
        DWORD Type; /*0: CpuSetInformation*/
        DWORD Id;
        WORD Group;
        BYTE LogicalProcessorIndex;
        BYTE CoreIndex;
        BYTE LastLevelCacheIndex;
        BYTE NumaNodeIndex;
        BYTE EfficiencyClass;
} cpu_set_info_t;

#define PERF_MAX_SETS 256
static ULONG perf_sets[PERF_MAX_SETS];
static int perf_set_count = -1; /*-1: not looked for yet; 0: every core alike*/

static void find_performance_sets(HMODULE k32) {
        get_system_cpu_set_information_t get_info =
                (get_system_cpu_set_information_t)(void *)GetProcAddress(k32, "GetSystemCpuSetInformation");
        ULONG len = 0, off;
        BYTE *buf;
        int best = -1, worst = 256;

        perf_set_count = 0;
        if (!get_info)
                return;
        get_info(NULL, 0, &len, GetCurrentProcess(), 0);
        if (!len || !(buf = malloc(len)))
                return;
        if (get_info(buf, len, &len, GetCurrentProcess(), 0)) {
                for (off = 0; off < len; off += ((cpu_set_info_t *)(buf + off))->Size) {
                        cpu_set_info_t *info = (cpu_set_info_t *)(buf + off);

                        if (info->Size == 0)
                                break;
                        if (info->Type != 0)
                                continue;
                        if (info->EfficiencyClass > best)
                                best = info->EfficiencyClass;
                        if (info->EfficiencyClass < worst)
                                worst = info->EfficiencyClass;
                }
                if (best > worst) {
                        for (off = 0; off < len && perf_set_count < PERF_MAX_SETS; off += ((cpu_set_info_t *)(buf + off))->Size) {
                                cpu_set_info_t *info = (cpu_set_info_t *)(buf + off);

                                if (info->Size == 0)
                                        break;
                                if (info->Type == 0 && info->EfficiencyClass == best)
                                        perf_sets[perf_set_count++] = info->Id;
                        }
                        pclog("Host: %i performance logical processors (efficiency class %i); the CPU threads ask for them\n",
                              perf_set_count, best);
                }
        }
        free(buf);
}

void thread_prefer_performance(void) {
        HMODULE k32 = GetModuleHandleA("kernel32.dll");
        set_thread_information_t set_info;
        set_thread_selected_cpu_sets_t set_sets;
        struct {
                ULONG Version, ControlMask, StateMask;
        } throttling = {1, 1, 0}; /*THREAD_POWER_THROTTLING_EXECUTION_SPEED, off*/

        if (!k32)
                return;
        set_info = (set_thread_information_t)(void *)GetProcAddress(k32, "SetThreadInformation");
        if (set_info)
                set_info(GetCurrentThread(), 3 /*ThreadPowerThrottling*/, &throttling, sizeof(throttling));
        if (perf_set_count < 0)
                find_performance_sets(k32);
        set_sets = (set_thread_selected_cpu_sets_t)(void *)GetProcAddress(k32, "SetThreadSelectedCpuSets");
        if (perf_set_count > 0 && set_sets)
                set_sets(GetCurrentThread(), perf_sets, perf_set_count);
}

typedef struct win_event_t {
        HANDLE handle;
} win_event_t;

event_t *thread_create_event() {
        win_event_t *event = malloc(sizeof(win_event_t));

        event->handle = CreateEvent(NULL, FALSE, FALSE, NULL);

        return (event_t *)event;
}

void thread_set_event(event_t *_event) {
        win_event_t *event = (win_event_t *)_event;

        SetEvent(event->handle);
}

void thread_reset_event(event_t *_event) {
        win_event_t *event = (win_event_t *)_event;

        ResetEvent(event->handle);
}

int thread_wait_event(event_t *_event, int timeout) {
        win_event_t *event = (win_event_t *)_event;

        if (timeout == -1)
                timeout = INFINITE;

        if (WaitForSingleObject(event->handle, timeout))
                return 1;
        return 0;
}

void thread_destroy_event(event_t *_event) {
        win_event_t *event = (win_event_t *)_event;

        CloseHandle(event->handle);

        free(event);
}

typedef struct win_mutex_t {
        HANDLE handle;
} win_mutex_t;

mutex_t *thread_create_mutex(void) {
        win_mutex_t *mutex = malloc(sizeof(win_mutex_t));

        mutex->handle = CreateSemaphore(NULL, 1, 1, NULL);

        return mutex;
}

void thread_lock_mutex(mutex_t *_mutex) {
        win_mutex_t *mutex = (win_mutex_t *)_mutex;

        WaitForSingleObject(mutex->handle, INFINITE);
}

void thread_unlock_mutex(mutex_t *_mutex) {
        win_mutex_t *mutex = (win_mutex_t *)_mutex;

        ReleaseSemaphore(mutex->handle, 1, NULL);
}

void thread_destroy_mutex(mutex_t *_mutex) {
        win_mutex_t *mutex = (win_mutex_t *)_mutex;

        CloseHandle(mutex->handle);

        free(mutex);
}
#else
#include <pthread.h>
#include <unistd.h>

#ifdef __APPLE__
#include <pthread/qos.h>
#endif
#ifdef __linux__
#include <sched.h>
#endif

#ifdef __linux__
/*Linux: the cores of the highest capacity (cpu_capacity, Arm big.LITTLE), or Intel's performance
  cores (the cpu_core PMU's cpus), when there are cores of two kinds.*/
static cpu_set_t perf_cpus;
static int perf_state = -1; /*-1: not looked for yet; 0: every core alike; 1: perf_cpus*/

static int read_int_file(const char *path, long *v) {
        FILE *f = fopen(path, "r");
        int ok;

        if (!f)
                return 0;
        ok = fscanf(f, "%ld", v) == 1;
        fclose(f);
        return ok;
}

static void find_performance_cpus(void) {
        long cap[CPU_SETSIZE];
        long best = -1, worst = -1;
        int n = 0, c;
        char path[96];
        FILE *f;

        perf_state = 0;
        CPU_ZERO(&perf_cpus);
        for (n = 0; n < CPU_SETSIZE; n++) {
                snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/cpu_capacity", n);
                if (!read_int_file(path, &cap[n]))
                        break;
                if (best < 0 || cap[n] > best)
                        best = cap[n];
                if (worst < 0 || cap[n] < worst)
                        worst = cap[n];
        }
        if (n && best > worst) {
                for (c = 0; c < n; c++)
                        if (cap[c] == best)
                                CPU_SET(c, &perf_cpus);
                perf_state = 1;
        } else if ((f = fopen("/sys/devices/cpu_core/cpus", "r"))) {
                /*Intel hybrid: a list such as 0-7 or 0-3,8*/
                int a, b;
                char sep;

                while (fscanf(f, "%d", &a) == 1) {
                        b = a;
                        sep = (char)fgetc(f);
                        if (sep == '-') {
                                if (fscanf(f, "%d", &b) != 1)
                                        break;
                                sep = (char)fgetc(f);
                        }
                        for (c = a; c <= b && c < CPU_SETSIZE; c++)
                                CPU_SET(c, &perf_cpus);
                        if (sep != ',')
                                break;
                }
                fclose(f);
                perf_state = CPU_COUNT(&perf_cpus) > 0;
        }
        if (perf_state)
                pclog("Host: %i performance cores; the CPU threads ask for them\n", CPU_COUNT(&perf_cpus));
}
#endif

void thread_prefer_performance(void) {
#ifdef __APPLE__
        /*Apple silicon runs user-interactive threads on its performance cores*/
        pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
#ifdef __linux__
        if (perf_state < 0)
                find_performance_cpus();
        if (perf_state > 0)
                sched_setaffinity(0, sizeof(perf_cpus), &perf_cpus);
#endif
}

typedef struct event_pthread_t {
        pthread_cond_t cond;
        pthread_mutex_t mutex;
        int state;
} event_pthread_t;

thread_t *thread_create(void (*thread_rout)(void *param), void *param) {
        pthread_t *thread = malloc(sizeof(pthread_t));

        pthread_create(thread, NULL, (void *)thread_rout, param);

        return thread;
}

void thread_kill(thread_t *handle) {
        pthread_t *thread = (pthread_t *)handle;

        pthread_cancel(*thread);
        pthread_join(*thread, NULL);

        free(thread);
}

event_t *thread_create_event() {
        event_pthread_t *event = malloc(sizeof(event_pthread_t));

        pthread_cond_init(&event->cond, NULL);
        pthread_mutex_init(&event->mutex, NULL);
        event->state = 0;

        return (event_t *)event;
}

void thread_set_event(event_t *handle) {
        event_pthread_t *event = (event_pthread_t *)handle;

        pthread_mutex_lock(&event->mutex);
        event->state = 1;
        pthread_cond_broadcast(&event->cond);
        pthread_mutex_unlock(&event->mutex);
}

void thread_reset_event(event_t *handle) {
        event_pthread_t *event = (event_pthread_t *)handle;

        pthread_mutex_lock(&event->mutex);
        event->state = 0;
        pthread_mutex_unlock(&event->mutex);
}

int thread_wait_event(event_t *handle, int timeout) {
        event_pthread_t *event = (event_pthread_t *)handle;
        struct timespec abstime;

#ifdef __linux__
        clock_gettime(CLOCK_REALTIME, &abstime);
#else
        struct timeval now;
        gettimeofday(&now, 0);
        abstime.tv_sec = now.tv_sec;
        abstime.tv_nsec = now.tv_usec * 1000UL;
#endif
        abstime.tv_nsec += (timeout % 1000) * 1000000;
        abstime.tv_sec += (timeout / 1000);
        if (abstime.tv_nsec > 1000000000) {
                abstime.tv_nsec -= 1000000000;
                abstime.tv_sec++;
        }

        pthread_mutex_lock(&event->mutex);
        if (timeout == -1) {
                while (!event->state)
                        pthread_cond_wait(&event->cond, &event->mutex);
        } else if (!event->state)
                pthread_cond_timedwait(&event->cond, &event->mutex, &abstime);
        pthread_mutex_unlock(&event->mutex);

        return 0;
}

void thread_destroy_event(event_t *handle) {
        event_pthread_t *event = (event_pthread_t *)handle;

        pthread_cond_destroy(&event->cond);
        pthread_mutex_destroy(&event->mutex);

        free(event);
}

void thread_sleep(int t) { usleep(t * 1000); }

typedef struct pt_mutex_t {
        pthread_mutex_t mutex;
} pt_mutex_t;

mutex_t *thread_create_mutex(void) {
        pt_mutex_t *mutex = malloc(sizeof(pt_mutex_t));

        pthread_mutex_init(&mutex->mutex, NULL);

        return mutex;
}

void thread_lock_mutex(mutex_t *_mutex) {
        pt_mutex_t *mutex = (pt_mutex_t *)_mutex;

        pthread_mutex_lock(&mutex->mutex);
}

void thread_unlock_mutex(mutex_t *_mutex) {
        pt_mutex_t *mutex = (pt_mutex_t *)_mutex;

        pthread_mutex_unlock(&mutex->mutex);
}

void thread_destroy_mutex(mutex_t *_mutex) {
        pt_mutex_t *mutex = (pt_mutex_t *)_mutex;

        pthread_mutex_destroy(&mutex->mutex);

        free(mutex);
}
#endif
