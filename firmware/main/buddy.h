#pragma once

#include <stdint.h>
#include <stdbool.h>

/* What the Mac tells us about its Claude Code sessions. Every word the screen
   shows lives in this firmware; the Mac only sends a short name (<= 10 chars,
   which fits the name line even if it's all W's), a kind code, and seconds.
   Sessions arrive pre-sorted: working first. */

#define BUDDY_MAX_SESSIONS 8
#define BUDDY_NAME_MAX     10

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
    char name[BUDDY_NAME_MAX + 1];
    uint8_t kind;
    uint32_t secs;    /* time in current state */
} buddy_session_t;

typedef struct {
    int count;
    buddy_session_t s[BUDDY_MAX_SESSIONS];
} buddy_state_t;

static inline bool buddy_working(const buddy_session_t *s) { return s->kind != KIND_IDLE; }
