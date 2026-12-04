#ifndef SERIAL_CLI_TASK_H
#define SERIAL_CLI_TASK_H

#include "esp_err.h"

esp_err_t serial_uart_init(void);
void cli_task_start(void);

#endif
