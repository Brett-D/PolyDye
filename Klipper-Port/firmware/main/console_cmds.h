#pragma once

#include "config_parse.h"

// Starts the serial console REPL on UART0. cfg is updated by `wifi connect`.
void console_start(app_config_t *cfg);
