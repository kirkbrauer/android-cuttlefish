/*
 * In-process System V message queue replacement for wmediumd on macOS.
 * See include/wmediumd_darwin/msgq.h for why.
 */
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/ipc.h>
#include <sys/msg.h>

#include "wmediumd_darwin/msgq.h"

/* the real functions, not the macros from msgq.h */
#undef msgget
#undef msgsnd
#undef msgrcv
#undef msgctl

#define WMD_MAX_QUEUES 64

struct wmd_msg {
	struct wmd_msg *next;
	long type;
	size_t len;
	unsigned char data[];
};

struct wmd_msgq {
	int in_use;
	struct wmd_msg *head, *tail;
	pthread_cond_t cond;
};

static pthread_mutex_t wmd_msgq_lock = PTHREAD_MUTEX_INITIALIZER;
static struct wmd_msgq wmd_msgqs[WMD_MAX_QUEUES] = {
	[0 ... WMD_MAX_QUEUES - 1] = { .cond = PTHREAD_COND_INITIALIZER },
};

static struct wmd_msgq *wmd_msgq_get(int msqid)
{
	if (msqid < 0 || msqid >= WMD_MAX_QUEUES || !wmd_msgqs[msqid].in_use)
		return NULL;
	return &wmd_msgqs[msqid];
}

int wmd_msgget(key_t key, int msgflg)
{
	int i;

	(void)msgflg;

	/* wmediumd only ever creates private queues */
	if (key != IPC_PRIVATE) {
		errno = ENOSYS;
		return -1;
	}

	pthread_mutex_lock(&wmd_msgq_lock);
	for (i = 0; i < WMD_MAX_QUEUES; i++) {
		if (!wmd_msgqs[i].in_use) {
			wmd_msgqs[i].in_use = 1;
			wmd_msgqs[i].head = wmd_msgqs[i].tail = NULL;
			pthread_mutex_unlock(&wmd_msgq_lock);
			return i;
		}
	}
	pthread_mutex_unlock(&wmd_msgq_lock);
	errno = ENOSPC;
	return -1;
}

int wmd_msgsnd(int msqid, const void *msgp, size_t msgsz, int msgflg)
{
	const long *mtype = msgp;
	struct wmd_msgq *q;
	struct wmd_msg *m;

	(void)msgflg; /* never full, so never blocks */

	if (*mtype < 1) {
		errno = EINVAL;
		return -1;
	}

	m = malloc(sizeof(*m) + msgsz);
	if (!m) {
		errno = ENOMEM;
		return -1;
	}
	m->next = NULL;
	m->type = *mtype;
	m->len = msgsz;
	memcpy(m->data, (const unsigned char *)msgp + sizeof(long), msgsz);

	pthread_mutex_lock(&wmd_msgq_lock);
	q = wmd_msgq_get(msqid);
	if (!q) {
		pthread_mutex_unlock(&wmd_msgq_lock);
		free(m);
		errno = EINVAL;
		return -1;
	}
	if (q->tail)
		q->tail->next = m;
	else
		q->head = m;
	q->tail = m;
	pthread_cond_broadcast(&q->cond);
	pthread_mutex_unlock(&wmd_msgq_lock);
	return 0;
}

/* msgrcv(2) type selection; returns the predecessor link to unlink from */
static struct wmd_msg **wmd_msgq_find(struct wmd_msgq *q, long msgtyp)
{
	struct wmd_msg **link, **best = NULL;

	for (link = &q->head; *link; link = &(*link)->next) {
		long type = (*link)->type;

		if (msgtyp == 0 || type == msgtyp)
			return link;
		if (msgtyp < 0 && type <= -msgtyp &&
		    (!best || type < (*best)->type))
			best = link;
	}
	return best;
}

ssize_t wmd_msgrcv(int msqid, void *msgp, size_t msgsz, long msgtyp,
		   int msgflg)
{
	struct wmd_msgq *q;
	struct wmd_msg **link, *m;
	size_t len;

	pthread_mutex_lock(&wmd_msgq_lock);
	for (;;) {
		q = wmd_msgq_get(msqid);
		if (!q) {
			pthread_mutex_unlock(&wmd_msgq_lock);
			errno = EIDRM;
			return -1;
		}

		link = wmd_msgq_find(q, msgtyp);
		if (link)
			break;

		if (msgflg & IPC_NOWAIT) {
			pthread_mutex_unlock(&wmd_msgq_lock);
			errno = ENOMSG;
			return -1;
		}
		pthread_cond_wait(&q->cond, &wmd_msgq_lock);
	}

	m = *link;
	if (m->len > msgsz && !(msgflg & MSG_NOERROR)) {
		pthread_mutex_unlock(&wmd_msgq_lock);
		errno = E2BIG;
		return -1;
	}

	*link = m->next;
	if (q->tail == m) {
		struct wmd_msg *p;

		q->tail = NULL;
		for (p = q->head; p; p = p->next)
			q->tail = p;
	}
	pthread_mutex_unlock(&wmd_msgq_lock);

	len = m->len < msgsz ? m->len : msgsz;
	*(long *)msgp = m->type;
	memcpy((unsigned char *)msgp + sizeof(long), m->data, len);
	free(m);
	return (ssize_t)len;
}

int wmd_msgctl(int msqid, int cmd, struct msqid_ds *buf)
{
	struct wmd_msgq *q;
	struct wmd_msg *m, *next;

	(void)buf;

	if (cmd != IPC_RMID) {
		errno = EINVAL;
		return -1;
	}

	pthread_mutex_lock(&wmd_msgq_lock);
	q = wmd_msgq_get(msqid);
	if (!q) {
		pthread_mutex_unlock(&wmd_msgq_lock);
		errno = EINVAL;
		return -1;
	}
	for (m = q->head; m; m = next) {
		next = m->next;
		free(m);
	}
	q->head = q->tail = NULL;
	q->in_use = 0;
	/* wake blocked receivers so they see EIDRM */
	pthread_cond_broadcast(&q->cond);
	pthread_mutex_unlock(&wmd_msgq_lock);
	return 0;
}
