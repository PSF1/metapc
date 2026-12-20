#ifndef _THREAD_H_
#define _THREAD_H_
typedef void thread_t;
thread_t *thread_create(void (*thread_rout)(void *param), void *param);
void thread_kill(thread_t *handle);

typedef void event_t;
event_t *thread_create_event();
void thread_set_event(event_t *event);
void thread_reset_event(event_t *_event);
int thread_wait_event(event_t *event, int timeout);
void thread_destroy_event(event_t *_event);

typedef void mutex_t;
mutex_t *thread_create_mutex(void);
void thread_lock_mutex(mutex_t *mutex);
void thread_unlock_mutex(mutex_t *mutex);
void thread_destroy_mutex(mutex_t *mutex);

void thread_sleep(int t);

/*Asks the host to run the calling thread on its fastest cores, on CPUs with cores of two kinds
  (performance and efficiency): for the threads that emulate the machine's CPUs, which wait for
  each other. Nothing where every core is alike.*/
void thread_prefer_performance(void);

#endif /* _THREAD_H_ */
