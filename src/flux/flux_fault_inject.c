/*
This file is part of Spindle.  For copyright information see the COPYRIGHT 
file in the top level directory, or at 
https://github.com/hpc/Spindle/blob/master/COPYRIGHT

This program is free software; you can redistribute it and/or modify it under
the terms of the GNU Lesser General Public License (as published by the Free Software
Foundation) version 2.1 dated February 1999.  This program is distributed in the
hope that it will be useful, but WITHOUT ANY WARRANTY; without even the IMPLIED
WARRANTY OF MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the terms 
and conditions of the GNU Lesser General Public License for more details.  You should 
have received a copy of the GNU Lesser General Public License along with this 
program; if not, write to the Free Software Foundation, Inc., 59 Temple
Place, Suite 330, Boston, MA 02111-1307 USA
*/

/* Flux plugin fault injection for startup resiliency testing */

#if !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include "spindle_launch.h"
#include "flux_fault_inject.h"

/* Check whether comma separated list contains item. */
static int list_contains(const char *list, const char *item)
{
   size_t len = strlen(item);
   const char *p = list;
   while (p && *p) {
      const char *end = strchr(p, ',');
      size_t n = end ? (size_t) (end - p) : strlen(p);
      if (n == len && strncmp(p, item, len) == 0)
         return 1;
      p = end ? end + 1 : NULL;
   }
   return 0;
}

/* Stall until the stall time elapses */
static void stall(void)
{
   const char *secs_s = getenv("SPINDLE_TEST_FLUX_STALL_SECS");
   struct timespec deadline;
   clock_gettime(CLOCK_MONOTONIC, &deadline);
   deadline.tv_sec += secs_s ? atoi(secs_s) : 300;
   while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &deadline, NULL) == EINTR);
}

int spindle_flux_test_fault_point(const char *point)
{
   char host[256];
   const char *stall_list = getenv("SPINDLE_TEST_FLUX_STALL");
   const char *fail_list = getenv("SPINDLE_TEST_FLUX_FAIL");
   const char *host_list = getenv("SPINDLE_TEST_FLUX_HOSTS");

   /* Fault injection is disabled unless at least one of
    * SPINDLE_TEST_FLUX_STALL or SPINDLE_TEST_FLUX_FAIL is set */
   if ((!stall_list || !*stall_list) && (!fail_list || !*fail_list))
      return 0;

   /* If SPINDLE_TEST_FLUX_HOSTS is set, faults are limited to the
    * listed hosts. */
   if (host_list && *host_list) {
      if (gethostname(host, sizeof(host)) != 0)
         return 0;
      host[sizeof(host) - 1] = '\0';
      if (!list_contains(host_list, host))
         return 0;
   }

   /* If this point is listed in SPINDLE_TEST_FLUX_STALL,
    * stall at the fault point. */
   if (stall_list && list_contains(stall_list, point)) {
      spindle_debug_printf(1, "Test fault: stalling at %s\n", point);
      stall();
   }

   /* If this point is listed in SPINDLE_TEST_FLUX_FAIL,
    * the caller is told to fail. */
   if (fail_list && list_contains(fail_list, point)) {
      spindle_debug_printf(1, "Test fault: failing at %s\n", point);
      return 1;
   }
   return 0;
}
