#pragma once

#include <stdbool.h>

void link_init(void);

/* True while a USB host (a computer, not just a charger) is on the port. */
bool link_host_present(void);
