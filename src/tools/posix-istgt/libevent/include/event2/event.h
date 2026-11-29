/*
 * libevent compatibility header — event.h
 *
 * Minimal subset of libevent2's public API, sufficient for posix-istgt.
 * Backend is poll(2); implementation lives in libevent/src/event.c.
 *
 * What we expose:
 *   - evutil_socket_t (from <event2/util.h>)
 *   - struct event_base, struct event (opaque)
 *   - Flags: EV_READ, EV_WRITE, EV_PERSIST, EV_TIMEOUT
 *   - event_base_new, event_base_free
 *   - event_base_dispatch
 *   - event_base_loopbreak, event_base_loopexit
 *   - event_base_got_break, event_base_got_exit
 *   - event_new, event_add, event_del, event_free
 *
 * Not implemented (and not used by istgt): bufferevent_*, evbuffer_*,
 * evhttp_*, evdns_*, signal events, priority queues, threading helpers.
 */

#ifndef POSIX_ISTGT_LIBEVENT_EVENT_H
#define POSIX_ISTGT_LIBEVENT_EVENT_H

#include <sys/time.h>
#include <event2/util.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Event-flag bits. Values chosen to be bitwise-disjoint. Same numeric
 * layout as upstream libevent so existing callers that hardcode masks
 * still work. */
#define EV_TIMEOUT  0x01
#define EV_READ     0x02
#define EV_WRITE    0x04
/* EV_SIGNAL (0x08) not implemented. */
#define EV_PERSIST  0x10

typedef void (*event_callback_fn)(evutil_socket_t fd, short events, void *arg);

struct event_base;
struct event;

struct event_base *event_base_new(void);
void               event_base_free(struct event_base *base);

int   event_base_dispatch(struct event_base *base);
int   event_base_loopbreak(struct event_base *base);
int   event_base_loopexit(struct event_base *base, const struct timeval *tv);

int   event_base_got_break(struct event_base *base);
int   event_base_got_exit(struct event_base *base);

struct event *event_new(struct event_base *base,
                        evutil_socket_t fd,
                        short events,
                        event_callback_fn cb,
                        void *arg);
int   event_add(struct event *ev, const struct timeval *timeout);
int   event_del(struct event *ev);
void  event_free(struct event *ev);

#ifdef __cplusplus
}
#endif

#endif /* POSIX_ISTGT_LIBEVENT_EVENT_H */
