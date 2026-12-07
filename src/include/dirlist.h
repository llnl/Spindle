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

#if !defined(DIRLIST_H_)
#define DIRLIST_H_

#include <stdint.h>

/**
 * Encoding of an opendir result, as produced by the server and stored in a
 * spindlens-dirlist file in the cache.  The same bytes are sent across the
 * network as the payload of LDCS_MSG_DIRLIST_NET_RESULT.
 *
 *   dirlist_header_t
 *   dirlist_entry_t[num_entries]     (in the order readdir returned them)
 *   char names[names_size]           (NUL terminated names, in entry order)
 *
 * If errcode is non-zero then opendir failed with that errno, and there are
 * no entries or names.  The entry and name arrays are tightly packed, and all
 * fields are fixed-size so the format doesn't depend on the dirent layout.
 **/

#define DIRLIST_MAGIC 0x5350444cu   /* "SPDL" */
#define DIRLIST_VERSION 1

typedef struct {
   uint32_t magic;
   uint32_t version;
   int32_t errcode;
   uint32_t num_entries;
   uint64_t names_size;
} dirlist_header_t;

typedef struct {
   uint64_t d_ino;
   uint64_t name_offset;
   uint16_t name_len;    /* strlen of name, not including NUL */
   uint8_t d_type;
   uint8_t pad[5];
} dirlist_entry_t;

#endif
