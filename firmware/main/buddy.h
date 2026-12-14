#pragma once

#include <stdint.h>
#include <stdbool.h>

/* What the Mac tells us about its Claude Code agents: every running session,
   plus each subagent a session has working for it. Every status word the
   screen shows lives in this firmware; the Mac only sends an id, a name that
   says what the agent is doing (<= 32 chars, shown on up to two lines), a
   kind code, and seconds. Agents arrive pre-sorted: working first, subagents
   right after their session. */

#define BUDDY_MAX_SESSIONS 12
#define BUDDY_NAME_MAX     32
#define BUDDY_ID_MAX       8

typedef enum {
    KIND_IDLE = 0,
    KIND_WORKING,     /* busy, nothing more specific known */
    KIND_THINKING,
    KIND_WRITING,     /* composing a reply */
    KIND_EDITING,
    KIND_READING,
    KIND_RUNNING,     /* shell command */
    KIND_SEARCHING,
    KIND_BROWSING,    /* web search / fetch */
    KIND_DELEGATING,  /* subagent */
    KIND__COUNT
} buddy_kind_t;

typedef struct {
    char id[BUDDY_ID_MAX + 1];       /* stable across frames; keeps the selection put */
    char name[BUDDY_NAME_MAX + 1];
    uint8_t kind;
    bool loop;        /* running a /loop: its Clawd carries a circular arrow */
    uint32_t secs;    /* time in current state */
} buddy_session_t;

typedef struct {
    int count;
    buddy_session_t s[BUDDY_MAX_SESSIONS];
} buddy_state_t;

static inline bool buddy_working(const buddy_session_t *s) { return s->kind != KIND_IDLE; }
