#ifndef COMAC_MONITOR_H
#define COMAC_MONITOR_H

#include "../include/comac_abi.h"

#define COMAC_MAX_VMS          4
#define COMAC_EVENT_QUEUE_SIZE 64

typedef struct comac_drv_event {
    cm_u32 event_type;
    cm_u32 reserved;
    cm_u64 arg0;
    cm_u64 arg1;
    cm_u64 arg2;
} comac_drv_event_t;

typedef struct comac_vm {
    cm_u32                in_use;
    cm_u32                destroying;
    LONG                  ref_count;
    KEVENT                destroy_event;
    PFILE_OBJECT          owner_file;

    cm_u32                vm_id;
    cm_u32                arch_bits;
    cm_u64                ram_bytes;
    void                 *guest_ram_va;
    cm_u64                guest_ram_pa;
    PMDL                  guest_ram_mdl;

    comac_passage_page_t *passage_va;
    cm_u64                passage_pa;
    PMDL                  passage_mdl;
    PMDL                  user_passage_mdl;
    void                 *user_passage_va;
    PEPROCESS             user_passage_proc;

    cm_u32                kernel_loaded;
    cm_u32                ev_head;
    cm_u32                ev_tail;
    comac_drv_event_t     events[COMAC_EVENT_QUEUE_SIZE];
} comac_vm_t;

#if defined(_M_AMD64) || defined(_M_X64)
extern void comac_passage_switch_x64(comac_passage_page_t *passage);
extern void comac_passage_return_to_host_x64(comac_passage_page_t *passage);
extern const cm_u8 comac_passage_code_start_x64[];
extern const cm_u8 comac_passage_code_end_x64[];
#elif defined(_M_IX86)
extern void __cdecl comac_passage_switch_x86(comac_passage_page_t *passage);
extern void __cdecl comac_passage_return_to_host_x86(comac_passage_page_t *passage);
extern const cm_u8 comac_passage_code_start_x86[];
extern const cm_u8 comac_passage_code_end_x86[];
#endif

cm_i32 comac_monitor_init(void);
void   comac_monitor_shutdown(void);
void   comac_monitor_cleanup_file(PFILE_OBJECT file_obj);
void   comac_monitor_get_info(comac_driver_info_t *info);
cm_i32 comac_monitor_create_vm(PFILE_OBJECT owner_file, comac_create_vm_req_t *req);
cm_i32 comac_monitor_destroy_vm(PFILE_OBJECT caller_file, cm_u32 vm_id);
cm_i32 comac_monitor_load_kernel(PFILE_OBJECT caller_file, const comac_load_kernel_req_t *req);
cm_i32 comac_monitor_run_slice(PFILE_OBJECT caller_file, comac_run_slice_req_t *req);
cm_i32 comac_monitor_map_passage(PFILE_OBJECT caller_file, comac_map_passage_req_t *req);
cm_i32 comac_monitor_submit_event(PFILE_OBJECT caller_file, const comac_submit_event_req_t *req);

#endif /* COMAC_MONITOR_H */
