/*
 * 140 Hz PC timer for the Hocus Pocus port.  The Apogee Sound System
 * FX and MUSIC entry points live in platform/audio.c.
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <pthread.h>

#include "ASS.H"

/* ------------------------------------------------------------------ */
/* Task scheduler (TS_*): real-time 140 Hz timer thread                */
/* ------------------------------------------------------------------ */

typedef struct Task {
	void (*fn)(void);
	int rate;
	pthread_t thread;
	int running;
	volatile int stop;
	struct Task *next;
} Task;

static pthread_mutex_t task_lock = PTHREAD_MUTEX_INITIALIZER;
static Task *task_list;

static void *task_thread(void *arg)
{
	Task *t = (Task *)arg;
	uint64_t interval_ns = 1000000000ull / (uint64_t)(t->rate > 0 ? t->rate : 1);
	struct timespec next;
	uint64_t base;

	clock_gettime(CLOCK_MONOTONIC, &next);
	base = (uint64_t)next.tv_sec * 1000000000ull + (uint64_t)next.tv_nsec;
	/* small initial delay so the first tick lands after one interval */
	base += interval_ns;

	while (!t->stop) {
		uint64_t sec, nsec;
		next.tv_sec = (time_t)(base / 1000000000ull);
		next.tv_nsec = (long)(base % 1000000000ull);
		while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL) != 0 && !t->stop)
			;
		if (t->stop)
			break;
		t->fn();
		base += interval_ns;
		/* if we fell far behind, resync instead of bursting */
		{
			struct timespec now;
			uint64_t now_ns;
			clock_gettime(CLOCK_MONOTONIC, &now);
			now_ns = (uint64_t)now.tv_sec * 1000000000ull + (uint64_t)now.tv_nsec;
			if (now_ns > base + interval_ns * 4)
				base = now_ns + interval_ns;
		}
	}
	return NULL;
}

static void start_task(Task *t)
{
	if (t->running)
		return;
	t->stop = 0;
	if (pthread_create(&t->thread, NULL, task_thread, t) == 0)
		t->running = 1;
}

void *TS_ScheduleTask(void *func, int rate, int priority, void *dataptr)
{
	Task *t;

	(void)priority; (void)dataptr;
	t = calloc(1, sizeof(*t));
	if (!t)
		return NULL;
	t->fn = (void (*)(void))func;
	t->rate = rate;
	pthread_mutex_lock(&task_lock);
	t->next = task_list;
	task_list = t;
	pthread_mutex_unlock(&task_lock);
	return t;
}

int TS_Dispatch(void)
{
	Task *t;
	pthread_mutex_lock(&task_lock);
	for (t = task_list; t; t = t->next)
		start_task(t);
	pthread_mutex_unlock(&task_lock);
	return 0;
}

int TS_Terminate(void *NodeToRemove)
{
	Task *t = (Task *)NodeToRemove, **pp;

	if (!t)
		return 0;
	pthread_mutex_lock(&task_lock);
	for (pp = &task_list; *pp; pp = &(*pp)->next) {
		if (*pp == t) {
			*pp = t->next;
			break;
		}
	}
	pthread_mutex_unlock(&task_lock);
	t->stop = 1;
	if (t->running) {
		pthread_join(t->thread, NULL);
		t->running = 0;
	}
	free(t);
	return 0;
}

int TS_Shutdown(void)
{
	Task *t;

	for (;;) {
		pthread_mutex_lock(&task_lock);
		t = task_list;
		if (t)
			task_list = t->next;
		pthread_mutex_unlock(&task_lock);
		if (!t)
			break;
		t->stop = 1;
		if (t->running) {
			pthread_join(t->thread, NULL);
			t->running = 0;
		}
		free(t);
	}
	return 0;
}
