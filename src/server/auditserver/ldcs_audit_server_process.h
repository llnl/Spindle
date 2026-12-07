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

#ifndef LDCS_AUDIT_SERVER_PROCESS_H
#define LDCS_AUDIT_SERVER_PROCESS_H

#if defined(__cplusplus)
extern "C" {
#endif

#include "ldcs_api.h"
#include "spindle_launch.h"
#include "stat_cache.h"
#include "force_exit.h"
#include "static_tls.h"   

typedef void* requestor_list_t;

/* client description structure */
typedef enum {
   LDCS_CLIENT_STATUS_ACTIVE,
   LDCS_CLIENT_STATUS_ACTIVE_PSEUDO,
   LDCS_CLIENT_STATUS_ENDED,
   LDCS_CLIENT_STATUS_FREE,
   LDCS_CLIENT_STATUS_UNKNOWN
} ldcs_client_status_t;

typedef enum {
   LDCS_PULL,
   LDCS_PUSH
} ldcs_dist_model_t;

struct ldcs_server_stat_entry_struct
{
  int                  cnt;
  long                 bytes;
  double               time;
};
typedef struct ldcs_server_stat_entry_struct ldcs_server_stat_entry_t;

struct ldcs_server_stat_struct
{
  int                  md_rank;
  int                  md_size;
  int                  md_fan_out;
  int                  num_connections;
  double               listen_time;
  double               select_time;
  double               starttime;

  ldcs_server_stat_entry_t libread;
  ldcs_server_stat_entry_t libstore;
  ldcs_server_stat_entry_t metadata;
  ldcs_server_stat_entry_t libdist;
  ldcs_server_stat_entry_t procdir;
  ldcs_server_stat_entry_t distdir;
  ldcs_server_stat_entry_t client_cb;
  ldcs_server_stat_entry_t server_cb;
  ldcs_server_stat_entry_t md_cb;
  ldcs_server_stat_entry_t clientmsg;
  ldcs_server_stat_entry_t bcast;
  ldcs_server_stat_entry_t preload;

  char *hostname;

};
typedef struct ldcs_server_stat_struct ldcs_server_stat_t;

struct ldcs_client_struct
{
  int                  connid;
  int                  lrank;
  int                  null_msg_cnt;
  ldcs_client_status_t state;
  char                 remote_location[MAX_PATH_LEN+1];
  int                  remote_pid;
  char                 remote_cwd[MAX_PATH_LEN+1];
  int                  query_open;
  int                  existance_query;
  int                  is_stat;
  int                  is_lstat;   
  int                  is_loader;
  int                  is_dirlist;
  int                  is_dso; 
  int                  numa_node;
  static_tls_info_t    *tls_info;
  char                 query_filename[MAX_PATH_LEN+1];    /* hash 1st key */
  char                 query_dirname[MAX_PATH_LEN+1];     /* hast 2nd key */
  char                 query_globalpath[MAX_PATH_LEN+2];  /* path to file in global fs (dirname+filename) */
  char                 *query_localpath;                /* path to file in local temporary fs (dirname+filename) */
  char                 query_aliasfrom[MAX_PATH_LEN+2];
  int                  query_is_numa_replicated;
  double               query_arrival_time;
  char                 *crash_exe;       /* CRASH_EXE payload held until this client's CRASH_REPORT */
  char                 *crash_corepath;  /* CRASH_COREPATH payload, likewise; NULL if none was sent */
};
typedef struct ldcs_client_struct ldcs_client_t;

typedef struct msgbundle_entry_t {
   unsigned char *cache;
   size_t position;
   void* node;
   struct msgbundle_entry_t *next;
   char name[16];
} msgbundle_entry_t;

typedef enum {
   CRASH_WAITER_LOCAL = 0,
   CRASH_WAITER_CHILD = 1
} crash_waiter_kind_t;

typedef void* node_peer_t;

typedef struct crash_waiter_t {
   crash_waiter_kind_t kind;
   int nc;
   int global_rank;
   node_peer_t peer;
} crash_waiter_t;


typedef struct {
   int32_t rank;
   int32_t pid;
   int64_t timestamp;
   char *hostname;
} crash_log_rank_t;

typedef struct crash_site_entry_t {
   char *site;
   size_t site_len;
   int resolved;
   crash_waiter_t waiter;
   int exemplar_rank;
   char *exemplar_corepath;
   crash_log_rank_t *log_ranks;
   int log_ranks_count;
   int log_ranks_cap;
} crash_site_entry_t;

struct ldcs_process_data_struct
{
  int client_table_size; 
  int client_table_used;
  int clients_connected;
  int client_counter;
  int clients_live;
  int serverid;
  int serverfd;
  int sent_exit_ready;
  int exit_readys_recvd;
  ldcs_dist_model_t dist_model;
  ldcs_client_t* client_table;
  char *commpath;               /* Single user-specified path for fifo, daemons, etc. */
                                /*   (Everything except the cachepath.) */
  char *cachepaths;             /* Up to 64 colon-separated list of candidate cachepaths. */
  char *cachepath;              /* The earliest path in the list available to all servers. */
                                /*   (Environment variables replaced, symbolic links realized.) */
  char *symbolic_cachepath;     /* The original representation of the cachepath. */
  char *parsed_cachepath;       /* The cachepath with environment variables replaced. */
                                /*   (Symbolic links, if any, remain.) */
  uint64_t cachepath_bitidx;    /* Bit index of valid cachepaths on a given server. */
  char *hostname;
  char *pythonprefix;
  char *crash_log;              /* Path of the crash-site log written by the root server. */
  char *localprefix;
  char *exec_excludes;
  char *numa_substrs;
  char *numa_excludes;   
  msgbundle_entry_t *msgbundle_entries;
  size_t msgbundle_cache_size_kb;
  int msgbundle_timeout_ms;
  int handling_bundle;
  number_t number;
  int preload_done;
  int exit_note_done;
  int exit_on_client_close;
  int num_exited_children_peers;
  int num_exited_parents;
  int num_alives;
  opt_t opts;
  requestor_list_t dso_requests;
  requestor_list_t file_requests;   
  requestor_list_t completed_dso_requests;
  requestor_list_t completed_file_requests;   
  requestor_list_t pending_stat_requests;
  requestor_list_t completed_stat_requests;
  requestor_list_t pending_lstat_requests;
  requestor_list_t completed_lstat_requests;
  requestor_list_t pending_ldso_requests;
  requestor_list_t completed_ldso_requests;
  requestor_list_t pending_dirlist_requests;
  requestor_list_t completed_dirlist_requests;
  requestor_list_t pending_tls_requests;
  requestor_list_t completed_tls_requests; 
   
  crash_site_entry_t *crash_sites;
  int crash_sites_count;
  int crash_sites_cap;

  /* multi daemon support */
  int md_rank;
  int md_size;
  int md_fan_out; 		/* number of childs */
  int md_listen_to_parent;
  unsigned int md_port;
  
  /* statistics */
  ldcs_server_stat_t server_stat;
};
typedef struct ldcs_process_data_struct ldcs_process_data_t;

int ldcs_audit_server_network_setup(unsigned int port, unsigned int num_ports, unique_id_t unique_id,
                                    void **packed_setup_data, int *data_size);
int ldcs_audit_server_process (spindle_args_t *args);
int ldcs_audit_server_run();

#define CLIENT_CB_AUX_FD INT32_MAX
int _ldcs_client_CB ( int fd, int nc, void *data );
int _ldcs_server_CB ( int infd, int serverid, void *data );

int _ldcs_client_process_clients_requests_after_end ( ldcs_process_data_t *ldcs_process_data );

int _ldcs_server_stat_init ( ldcs_server_stat_t *server_stat );
int _ldcs_server_stat_print ( ldcs_server_stat_t *server_stat );

requestor_list_t metadata_pending_requests(ldcs_process_data_t *procdata, metadata_t mdtype);
requestor_list_t metadata_completed_requests(ldcs_process_data_t *procdata, metadata_t mdtype);
   
#if defined(__cplusplus)
}
#endif

#endif
