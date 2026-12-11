#pragma once

#include <stdbool.h>
#include "buddy.h"

void ui_init(void);

/* Called by the link task for each status frame from the Mac. */
void ui_set_state(const buddy_state_t *st);

/* Touch activity. Returns true if the screen was dimmed and this touch only
   woke it (the caller swallows that press). */
bool ui_mark_activity(void);
