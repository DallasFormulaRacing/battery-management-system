#ifndef MAINCANJOB_H
#define MAINCANJOB_H

#include "cmsis_os2.h"
#include "fdcan.h"

void main_can_job_runner(void *argument);

extern const osThreadAttr_t main_can_job_runner_attributes;
#endif
