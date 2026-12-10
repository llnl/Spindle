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

#include "ldcs_cobo.h"
#include "cobo_comm.h"
#include "spindle_debug.h"
#include "ldcs_api.h"
#include "fe_comm.h"
#include "config.h"
#include <assert.h>
#include <stdlib.h>
#include <sys/select.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>
#include <errno.h>

static int read_msg(int fd, ldcs_message_t *msg)
{
   int result;

   result = ll_read(fd, msg, sizeof(*msg));
   if (result == -1)
      return -1;

   if (msg->header.len) {
      msg->data = (char *) malloc(msg->header.len);
      result = ll_read(fd, msg->data, msg->header.len);
      if (result == -1) {
         free(msg->data);
         return -1;
      }
   }
   else {
      msg->data = NULL;
   }

   return 0;
}

/* Reads count failure records from the root server. */
static void read_startup_failures(int root_fd, int count, char **hostlist, int numhosts)
{
   cobo_failure_t *failures = malloc(count * sizeof(cobo_failure_t));
   int i, valid;

   valid = ldcs_cobo_read_fd_timeout(root_fd, failures, count * sizeof(cobo_failure_t),
                                     cobo_get_startup_timeout_ms()) >= 0;
   for (i = 0; valid && i < count; i++) {
      if (failures[i].rank < 0 || failures[i].rank >= numhosts)
         valid = 0;
   }
   if (valid)
      spindle_fe_set_init_error_failures(failures, count, hostlist);
   else
      spindle_fe_set_init_error("invalid startup report received");
   free(failures);
}

int ldcs_audit_server_fe_md_open ( char **hostlist, int numhosts, unsigned int port, unsigned int num_ports,
                                   unique_id_t unique_id, 
                                   void **data  ) {
   (void)data;
   int rc=0;
   int *portlist;
   int root_fd, reply;
   unsigned int i;

   assert(num_ports >= 1);
   portlist = malloc(sizeof(int) * (num_ports+1));
   for (i = 0; i < num_ports; i++) {
      portlist[i] = port + i;
   }
   portlist[num_ports] = 0;

   debug_printf2("Opening with port %d - %d\n", portlist[0], portlist[num_ports-1]);
   rc = cobo_server_open(unique_id, hostlist, numhosts, portlist, num_ports);
   free(portlist);
   if (rc != COBO_SUCCESS) {
      spindle_fe_set_init_error("could not connect to the Spindle server on %s", hostlist[0]);
      return -1;
   }

   if (cobo_server_get_root_socket(&root_fd) != COBO_SUCCESS) {
      spindle_fe_set_init_error("could not connect to the Spindle server on %s", hostlist[0]);
      return -1;
   }

   /* startup failure report handling */
   errno = 0;
   if (ldcs_cobo_read_fd_timeout(root_fd, &reply, sizeof(reply), 4 * cobo_get_startup_timeout_ms()) < 0) {
      if (errno == ETIMEDOUT)
         spindle_fe_set_init_error("no startup report received from server on %s within %d seconds",
                                   hostlist[0], 4 * cobo_get_startup_timeout_ms() / 1000);
      else
         spindle_fe_set_init_error("server on %s exited during startup", hostlist[0]);
      return -1;
   }
   if (reply == COBO_READY_ACK)
      return 0;

   /* a failed startup sends -n followed by n failure records */
   if (reply < 0 && reply >= -numhosts) {
      read_startup_failures(root_fd, -reply, hostlist, numhosts);
      /* the root server waits for this close before exiting */
      cobo_server_close();
      return -1;
   }

   spindle_fe_set_init_error("unexpected startup acknowledgement %d from Spindle servers", reply);
   return -1;
}

int ldcs_audit_server_fe_md_waitfor_close()
{
   int root_fd, result;
   ldcs_message_t out_msg;

   debug_printf2("Blocking while waiting for spindle exit\n");

   cobo_server_get_root_socket(&root_fd);
   for (;;) {
      memset(&out_msg, 0, sizeof(out_msg));
      result = read_msg(root_fd, &out_msg);
      if (result == -1) {
         err_printf("ERROR reading message while waiting for server close\n");
         return -1;
      }
      if (out_msg.header.type == LDCS_MSG_EXIT_READY)
         return 0;
      err_printf("Unexpected message of type %d\n", (int) out_msg.header.type);
   }
}

int ldcs_audit_server_fe_md_waitfor_alive()
{
   int fd;
   ldcs_message_t out_msg;

   debug_printf2("Blocking while waiting for spindle alive\n");

   cobo_server_get_root_socket(&fd);

   memset(&out_msg, 0, sizeof(out_msg));
   if (read_msg_timeout(fd, &out_msg, cobo_get_startup_timeout_ms()) == -1) {
      err_printf("No alive response from Spindle servers within %d seconds\n", cobo_get_startup_timeout_ms() / 1000);
      return -1;
   }
   if (out_msg.header.type == LDCS_MSG_ALIVE_RESP)
      return 0;
   err_printf("Unexpected message of type %d\n", (int) out_msg.header.type);
   return -1;
}

int ldcs_audit_server_fe_md_waitfor_preload()
{
   int fd;
   ldcs_message_t out_msg;

   debug_printf2("Blocking while waiting for spindle preload\n");

   cobo_server_get_root_socket(&fd);

   memset(&out_msg, 0, sizeof(out_msg));
   if (read_msg(fd, &out_msg) == -1) {
      err_printf("ERROR reading message while waiting for server preload\n");
      return -1;
   }
   if (out_msg.header.type == LDCS_MSG_PRELOAD_DONE)
      return 0;
   err_printf("Unexpected message of type %d\n", (int) out_msg.header.type);
   return -1;
}

int ldcs_audit_server_fe_md_close ( void *data  ) {
   (void)data;
   ldcs_message_t out_msg;
   int root_fd;

   debug_printf("Sending exit message to daemons\n");
   out_msg.header.type = LDCS_MSG_EXIT;
   out_msg.header.len = 0;
   out_msg.data = NULL;

   cobo_server_get_root_socket(&root_fd);
   /* We use write_msg_nosignal to avoid SIGPIPE if the socket is broken.
    * We're exiting here, so ignore if the server already exited. */
   write_msg_nosignal(root_fd, &out_msg);
   return cobo_server_close();
}

int ldcs_audit_server_fe_broadcast(ldcs_message_t *msg, void *data)
{
   (void)data;
   int root_fd;

   debug_printf("Broadcasting message %s to daemons\n",_message_type_to_str( msg->header.type ) );

   cobo_server_get_root_socket(&root_fd);
   return write_msg_nosignal(root_fd, msg);
}


