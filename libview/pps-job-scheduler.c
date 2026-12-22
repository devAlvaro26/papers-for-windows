/* pps-job-scheduler.c
 *  this file is part of papers, a gnome document viewer
 *
 * Copyright (C) 2008 Carlos Garcia Campos <carlosgc@gnome.org>
 *
 * Papers is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * Papers is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 */

#include "pps-job-scheduler.h"

#ifdef G_LOG_DOMAIN
#undef G_LOG_DOMAIN
#endif
#define G_LOG_DOMAIN "PpsJobScheduler"

typedef struct _PpsSchedulerJob {
	PpsJob *job;
	gint priority;
	gboolean queued;
} PpsSchedulerJob;

static GMutex pps_scheduler_mutex;
static gint pps_queued_by_priority[PPS_JOB_N_PRIORITIES] = { 0 };

static gpointer
pps_jobs_hash_init (gpointer data)
{
	return g_hash_table_new (NULL, NULL);
}

static GHashTable *
pps_jobs_hash (void)
{
	static GOnce once_init = G_ONCE_INIT;
	g_once (&once_init, pps_jobs_hash_init, NULL);
	return once_init.retval;
}

static void
pps_scheduler_job_free (PpsSchedulerJob *job)
{
	if (!job)
		return;

	g_object_unref (job->job);
	g_free (job);
}

static void
pps_scheduler_job_destroy (PpsSchedulerJob *job)
{
	g_debug ("destroying job: %s", PPS_GET_TYPE_NAME (job->job));

	g_mutex_lock (&pps_scheduler_mutex);
	if (job->queued) {
		gint priority = g_atomic_int_get (&job->priority);
		if (priority >= 0 && priority < PPS_JOB_N_PRIORITIES)
			pps_queued_by_priority[priority]--;
		job->queued = FALSE;
	}
	if (g_hash_table_lookup (pps_jobs_hash (), job->job) == job)
		g_hash_table_remove (pps_jobs_hash (), job->job);
	g_mutex_unlock (&pps_scheduler_mutex);

	pps_scheduler_job_free (job);
}

static void
pps_job_thread (PpsSchedulerJob *scheduler_job, gpointer data)
{
	PpsJob *job = scheduler_job->job;

	g_mutex_lock (&pps_scheduler_mutex);
	if (scheduler_job->queued) {
		gint priority = g_atomic_int_get (&scheduler_job->priority);
		if (priority >= 0 && priority < PPS_JOB_N_PRIORITIES)
			pps_queued_by_priority[priority]--;
		scheduler_job->queued = FALSE;
	}
	g_mutex_unlock (&pps_scheduler_mutex);

	g_debug ("running thread for job: %s", PPS_GET_TYPE_NAME (job));

	if (!g_cancellable_is_cancelled (pps_job_get_cancellable (job)))
		pps_job_run (job);

	pps_scheduler_job_destroy (scheduler_job);
}

static gint
job_priority_compare (PpsSchedulerJob *a,
                      PpsSchedulerJob *b,
                      gpointer data)
{
	return g_atomic_int_get (&a->priority) - g_atomic_int_get (&b->priority);
}

static gpointer
pps_job_scheduler_init (gpointer data)
{
	/* We limit the thread numbers to 8 since threads above 8 may result
	 * increased latency on some machine. For example, AMD 5950x.
	 */
	GThreadPool *pool = g_thread_pool_new_full ((GFunc) pps_job_thread, NULL,
	                                            (GDestroyNotify) pps_scheduler_job_destroy,
	                                            /* MIN (8, g_get_num_processors()),
	                                             * Temporary remove multi-threading. See
	                                             * https://gitlab.gnome.org/GNOME/papers/-/issues/107
	                                             * for more context
	                                             */
	                                            1,
	                                            TRUE, NULL);

	g_thread_pool_set_sort_function (pool, (GCompareDataFunc) job_priority_compare, NULL);

	return pool;
}

static GThreadPool *
pps_thread_pool (void)
{
	static GOnce once_init = G_ONCE_INIT;
	g_once (&once_init, pps_job_scheduler_init, NULL);
	return once_init.retval;
}

static void
pps_job_queue_push (PpsSchedulerJob *job)
{
	GThreadPool *pool = pps_thread_pool ();
	gint priority = g_atomic_int_get (&job->priority);

	g_debug ("pushing job: %s, priority: %d",
	         PPS_GET_TYPE_NAME (job->job), priority);

	g_mutex_lock (&pps_scheduler_mutex);
	job->queued = TRUE;
	if (priority >= 0 && priority < PPS_JOB_N_PRIORITIES)
		pps_queued_by_priority[priority]++;
	g_hash_table_insert (pps_jobs_hash (), job->job, job);
	g_thread_pool_push (pool, job, NULL);
	g_mutex_unlock (&pps_scheduler_mutex);
}

void
pps_job_scheduler_push_job (PpsJob *job,
                            PpsJobPriority priority)
{
	PpsSchedulerJob *s_job;

	s_job = g_new0 (PpsSchedulerJob, 1);
	s_job->job = g_object_ref (job);
	g_atomic_int_set (&s_job->priority, (gint) priority);

	pps_job_queue_push (s_job);
}

void
pps_job_scheduler_update_job (PpsJob *job,
                              PpsJobPriority priority)
{
	GThreadPool *pool = pps_thread_pool ();
	PpsSchedulerJob *s_job;

	g_debug ("update priority for job: %s, priority %d",
	         PPS_GET_TYPE_NAME (job), priority);

	g_mutex_lock (&pps_scheduler_mutex);
	s_job = g_hash_table_lookup (pps_jobs_hash (), job);
	if (s_job != NULL && s_job->queued) {
		gint old_priority = g_atomic_int_get (&s_job->priority);
		gint new_priority = (gint) priority;

		if (old_priority != new_priority &&
		    new_priority >= 0 && new_priority < PPS_JOB_N_PRIORITIES) {
			if (old_priority >= 0 && old_priority < PPS_JOB_N_PRIORITIES)
				pps_queued_by_priority[old_priority]--;
			g_atomic_int_set (&s_job->priority, new_priority);
			pps_queued_by_priority[new_priority]++;
		}
		if (priority == PPS_JOB_PRIORITY_URGENT)
			g_thread_pool_move_to_front (pool, s_job);
	}
	g_mutex_unlock (&pps_scheduler_mutex);
}

gboolean
_pps_job_scheduler_has_higher_priority_job (PpsJobPriority priority)
{
	gboolean has_higher = FALSE;

	g_mutex_lock (&pps_scheduler_mutex);
	for (gint p = 0; p < (gint) priority && p < PPS_JOB_N_PRIORITIES; p++) {
		if (pps_queued_by_priority[p] > 0) {
			has_higher = TRUE;
			break;
		}
	}
	g_mutex_unlock (&pps_scheduler_mutex);

	return has_higher;
}

/**
 * pps_job_scheduler_wait:
 *
 * Synchronously waits until all jobs are done.
 * Remember that main loop is not running already probably.
 */
void
pps_job_scheduler_wait (void)
{
	g_debug ("Waiting for empty job list");

	while (g_thread_pool_unprocessed (pps_thread_pool ()))
		g_usleep (100);

	g_debug ("Job list is empty");
}
