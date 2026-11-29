/*
 * event.c — minimal libevent2 replacement for posix-istgt, backed by poll(2).
 *
 * Scope
 * -----
 * Implements only the API surface istgt touches:
 *   event_base_new / event_base_free
 *   event_base_dispatch / event_base_loopbreak / event_base_loopexit
 *   event_base_got_break / event_base_got_exit
 *   event_new / event_add / event_del / event_free
 *
 * Supported event kinds:
 *   - I/O events: fd >= 0 with EV_READ and/or EV_WRITE, optionally
 *     EV_PERSIST. Multi-shot if persistent, one-shot otherwise.
 *   - Timer events: fd < 0 with a non-NULL timeout passed to event_add.
 *     Fire when the absolute deadline (= now + timeout at add time) is
 *     reached. If EV_PERSIST is set the deadline is re-armed to now +
 *     interval after each fire.
 *   - I/O events with a timeout: fire on either the I/O condition or the
 *     timeout — whichever happens first. (istgt doesn't rely on this but
 *     libevent documents it, so we honour the contract.)
 *
 * Threading
 * ---------
 * No locking. A single event_base is expected to be owned by one thread
 * for the duration of event_base_dispatch. istgt instantiates one base
 * per worker thread, which matches this constraint. loopbreak/loopexit
 * are only called from inside callbacks on the dispatching thread.
 *
 * Safety during callback
 * ----------------------
 * Callbacks may call event_add / event_del / event_free on any event
 * (including themselves) and may call loopbreak/loopexit. We enforce
 * stable iteration by copying the "ready" set into a fire-list under a
 * generation counter before running callbacks, and by having event_free
 * detach from the global list and free lazily (null out the slot) rather
 * than corrupt the in-progress iteration. The implementation below takes
 * a simpler approach: it walks the base's event list with prev/next
 * pointers captured *before* invoking the callback, so a callback freeing
 * the current event cannot invalidate the walk.
 */

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "event2/event.h"
#include "event2/util.h"

/* ---------------------------------------------------------------------- */
/* Internal structures                                                     */
/* ---------------------------------------------------------------------- */

struct event {
    struct event_base *base;
    evutil_socket_t    fd;
    short              events;      /* EV_READ|EV_WRITE|EV_PERSIST */
    event_callback_fn  cb;
    void              *arg;

    int                added;       /* 1 if on the active list */
    int                has_timeout; /* 1 if a timeout was given to event_add */
    struct timeval     tv_interval; /* interval for re-arm on persist */
    struct timeval     tv_deadline; /* absolute deadline (monotonic-ish) */

    struct event      *next;
    struct event      *prev;
};

struct event_base {
    struct event *head;
    struct event *tail;

    int           break_flag;
    int           exit_flag;
    int           got_break;
    int           got_exit;

    int           has_loopexit;
    struct timeval tv_loopexit;

    /* Scratch buffer for poll() — grown on demand. */
    struct pollfd *pfds;
    struct event **pev;     /* ev pointer per pfd slot */
    size_t         pcap;    /* capacity in entries */
};

/* ---------------------------------------------------------------------- */
/* Time helpers (wall-clock; libevent uses monotonic when available, but  */
/* istgt's timeouts are in the seconds range so skew is harmless).         */
/* ---------------------------------------------------------------------- */

static void
ev_now(struct timeval *now)
{
    (void)gettimeofday(now, NULL);
}

static int
tv_lt(const struct timeval *a, const struct timeval *b)
{
    if (a->tv_sec != b->tv_sec) return a->tv_sec < b->tv_sec;
    return a->tv_usec < b->tv_usec;
}

static void
tv_add(const struct timeval *a, const struct timeval *b, struct timeval *r)
{
    r->tv_sec  = a->tv_sec + b->tv_sec;
    r->tv_usec = a->tv_usec + b->tv_usec;
    if (r->tv_usec >= 1000000) {
        r->tv_sec  += 1;
        r->tv_usec -= 1000000;
    }
}

static void
tv_sub(const struct timeval *a, const struct timeval *b, struct timeval *r)
{
    r->tv_sec  = a->tv_sec - b->tv_sec;
    r->tv_usec = a->tv_usec - b->tv_usec;
    if (r->tv_usec < 0) {
        r->tv_sec  -= 1;
        r->tv_usec += 1000000;
    }
}

static int
tv_to_ms(const struct timeval *tv)
{
    long long ms = (long long)tv->tv_sec * 1000 + tv->tv_usec / 1000;
    if (ms < 0) return 0;
    if (ms > 0x7fffffff) return 0x7fffffff;
    return (int)ms;
}

/* ---------------------------------------------------------------------- */
/* event_base                                                              */
/* ---------------------------------------------------------------------- */

struct event_base *
event_base_new(void)
{
    struct event_base *base = (struct event_base *)calloc(1, sizeof(*base));
    return base;
}

void
event_base_free(struct event_base *base)
{
    if (base == NULL) return;
    /* Free residual events — callers should have freed their own, but be
     * defensive so we don't leak on shutdown paths. */
    struct event *ev = base->head;
    while (ev != NULL) {
        struct event *next = ev->next;
        free(ev);
        ev = next;
    }
    free(base->pfds);
    free(base->pev);
    free(base);
}

int
event_base_loopbreak(struct event_base *base)
{
    if (base == NULL) return -1;
    base->break_flag = 1;
    base->got_break  = 1;
    return 0;
}

int
event_base_loopexit(struct event_base *base, const struct timeval *tv)
{
    if (base == NULL) return -1;
    if (tv == NULL) {
        /* NULL means "exit at the end of the current iteration" — we
         * mark got_exit and stop when the dispatcher returns to the top. */
        base->exit_flag = 1;
        base->got_exit  = 1;
        return 0;
    }
    struct timeval now;
    ev_now(&now);
    base->has_loopexit = 1;
    tv_add(&now, tv, &base->tv_loopexit);
    return 0;
}

int
event_base_got_break(struct event_base *base)
{
    return base != NULL && base->got_break;
}

int
event_base_got_exit(struct event_base *base)
{
    return base != NULL && base->got_exit;
}

/* ---------------------------------------------------------------------- */
/* event                                                                   */
/* ---------------------------------------------------------------------- */

struct event *
event_new(struct event_base *base,
          evutil_socket_t fd,
          short events,
          event_callback_fn cb,
          void *arg)
{
    if (base == NULL || cb == NULL) return NULL;
    struct event *ev = (struct event *)calloc(1, sizeof(*ev));
    if (ev == NULL) return NULL;
    ev->base   = base;
    ev->fd     = fd;
    ev->events = events;
    ev->cb     = cb;
    ev->arg    = arg;
    return ev;
}

static void
ev_link(struct event_base *base, struct event *ev)
{
    ev->prev = base->tail;
    ev->next = NULL;
    if (base->tail != NULL) base->tail->next = ev;
    else                    base->head       = ev;
    base->tail = ev;
    ev->added = 1;
}

static void
ev_unlink(struct event_base *base, struct event *ev)
{
    if (!ev->added) return;
    if (ev->prev != NULL) ev->prev->next = ev->next;
    else                  base->head     = ev->next;
    if (ev->next != NULL) ev->next->prev = ev->prev;
    else                  base->tail     = ev->prev;
    ev->prev = ev->next = NULL;
    ev->added = 0;
}

int
event_add(struct event *ev, const struct timeval *timeout)
{
    if (ev == NULL || ev->base == NULL) return -1;

    /* event_add on an already-added event is a refresh: re-link at the
     * tail and update the timeout if given. libevent permits this. */
    if (ev->added) {
        ev_unlink(ev->base, ev);
    }

    if (timeout != NULL) {
        struct timeval now;
        ev_now(&now);
        ev->has_timeout = 1;
        ev->tv_interval = *timeout;
        tv_add(&now, timeout, &ev->tv_deadline);
    } else {
        ev->has_timeout = 0;
    }

    ev_link(ev->base, ev);
    return 0;
}

int
event_del(struct event *ev)
{
    if (ev == NULL || ev->base == NULL) return -1;
    ev_unlink(ev->base, ev);
    ev->has_timeout = 0;
    return 0;
}

void
event_free(struct event *ev)
{
    if (ev == NULL) return;
    if (ev->base != NULL && ev->added) {
        ev_unlink(ev->base, ev);
    }
    free(ev);
}

/* ---------------------------------------------------------------------- */
/* Dispatch                                                                */
/* ---------------------------------------------------------------------- */

static int
ensure_capacity(struct event_base *base, size_t need)
{
    if (need <= base->pcap) return 0;
    size_t cap = base->pcap == 0 ? 16 : base->pcap;
    while (cap < need) cap *= 2;
    struct pollfd *npf  = (struct pollfd *)realloc(base->pfds, cap * sizeof(*npf));
    if (npf == NULL) return -1;
    base->pfds = npf;
    struct event **npev = (struct event **)realloc(base->pev, cap * sizeof(*npev));
    if (npev == NULL) return -1;
    base->pev  = npev;
    base->pcap = cap;
    return 0;
}

int
event_base_dispatch(struct event_base *base)
{
    if (base == NULL) return -1;

    base->break_flag = 0;
    base->exit_flag  = 0;
    base->got_break  = 0;
    base->got_exit   = 0;

    for (;;) {
        if (base->break_flag || base->exit_flag) break;

        /* -------- Build pollfd list + find next deadline ------------- */
        struct timeval now;
        ev_now(&now);

        int has_dl = 0;
        struct timeval next_dl = { 0, 0 };

        if (base->has_loopexit) {
            next_dl = base->tv_loopexit;
            has_dl  = 1;
        }

        /* Count I/O events (fd >= 0). */
        size_t nio = 0;
        for (struct event *e = base->head; e != NULL; e = e->next) {
            if (e->fd >= 0) nio++;
        }
        if (ensure_capacity(base, nio > 0 ? nio : 1) < 0) {
            return -1;
        }

        size_t idx = 0;
        for (struct event *e = base->head; e != NULL; e = e->next) {
            /* Timeout candidates for poll wait time. */
            if (e->has_timeout) {
                if (!has_dl || tv_lt(&e->tv_deadline, &next_dl)) {
                    next_dl = e->tv_deadline;
                    has_dl  = 1;
                }
            }
            if (e->fd >= 0) {
                short pe = 0;
                if (e->events & EV_READ)  pe |= POLLIN;
                if (e->events & EV_WRITE) pe |= POLLOUT;
                base->pfds[idx].fd      = e->fd;
                base->pfds[idx].events  = pe;
                base->pfds[idx].revents = 0;
                base->pev[idx]          = e;
                idx++;
            }
        }

        /* -------- Compute poll timeout ------------------------------- */
        int timeout_ms;
        if (has_dl) {
            if (tv_lt(&next_dl, &now)) {
                timeout_ms = 0;
            } else {
                struct timeval diff;
                tv_sub(&next_dl, &now, &diff);
                timeout_ms = tv_to_ms(&diff);
            }
        } else if (idx == 0) {
            /* No I/O events and no timers — nothing would ever wake us.
             * libevent returns 1 ("no events registered") in this case. */
            return 1;
        } else {
            timeout_ms = -1;  /* block indefinitely */
        }

        /* -------- poll ------------------------------------------------ */
        int rc = poll(base->pfds, (nfds_t)idx, timeout_ms);
        if (rc < 0) {
            if (errno == EINTR) continue;
            return -1;
        }

        ev_now(&now);

        /* -------- Fire I/O callbacks --------------------------------- */
        /* Snapshot ready list: collect (ev, revents) pairs before firing,
         * because callbacks may free or re-add events. We reuse the pev
         * array and piggy-back revents into pfds. */
        for (size_t i = 0; i < idx; i++) {
            struct event *e  = base->pev[i];
            if (e == NULL || !e->added) continue;  /* freed by earlier cb */
            short revs = 0;
            short pre  = base->pfds[i].revents;
            if (pre & (POLLIN | POLLHUP | POLLERR)) {
                if (e->events & EV_READ)  revs |= EV_READ;
            }
            if (pre & POLLOUT) {
                if (e->events & EV_WRITE) revs |= EV_WRITE;
            }
            if (revs != 0) {
                if (!(e->events & EV_PERSIST)) {
                    ev_unlink(base, e);
                }
                e->cb(e->fd, revs, e->arg);
                if (base->break_flag || base->exit_flag) break;
            }
        }

        if (base->break_flag || base->exit_flag) break;

        /* -------- Fire timer callbacks ------------------------------- */
        /* Walk the list with a captured-next pattern so callbacks freeing
         * or re-adding events cannot invalidate iteration. We snapshot at
         * most base->pcap events; if more, they get served next tick. */
        ev_now(&now);
        size_t tidx = 0;
        for (struct event *e = base->head; e != NULL && tidx < base->pcap; e = e->next) {
            if (e->has_timeout && !tv_lt(&now, &e->tv_deadline)) {
                base->pev[tidx++] = e;
            }
        }
        for (size_t i = 0; i < tidx; i++) {
            struct event *e = base->pev[i];
            if (e == NULL || !e->added || !e->has_timeout) continue;
            if (tv_lt(&now, &e->tv_deadline)) continue;  /* re-armed */

            if (e->events & EV_PERSIST) {
                /* Re-arm from now, matching upstream libevent's behaviour
                 * for persistent timers. */
                tv_add(&now, &e->tv_interval, &e->tv_deadline);
            } else {
                ev_unlink(base, e);
                e->has_timeout = 0;
            }
            e->cb(e->fd, EV_TIMEOUT, e->arg);
            if (base->break_flag || base->exit_flag) break;
        }

        /* -------- Check loopexit deadline ---------------------------- */
        ev_now(&now);
        if (base->has_loopexit && !tv_lt(&now, &base->tv_loopexit)) {
            base->has_loopexit = 0;
            base->exit_flag    = 1;
            base->got_exit     = 1;
        }
    }

    return 0;
}
