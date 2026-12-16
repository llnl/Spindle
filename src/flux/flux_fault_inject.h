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

#ifndef _FLUX_FAULT_INJECT_H
#define _FLUX_FAULT_INJECT_H

#include <flux/core.h>

/* Fault injection for startup resiliency testing.  Stalls if point is
   listed in SPINDLE_TEST_FLUX_STALL.  Returns 1 if point is listed in
   SPINDLE_TEST_FLUX_FAIL, and 0 otherwise. */
int spindle_flux_test_fault_point(const char *point);

/* Returns 1 if point is listed in SPINDLE_TEST_FLUX_FAIL. */
int spindle_flux_test_fails(const char *point);

/* Fault injection points implemented at Flux operations that return late or never.
   For indefinite stalls, returns a future that is never fulfilled to be waited on in
   place of the real request. */
flux_future_t *spindle_flux_test_stalled_lookup(flux_t *h, const char *point, double *limit);
flux_future_t *spindle_flux_test_stalled_future(flux_t *h, const char *point, double *limit);

#endif
