/* The handful of SVC wrappers the FS payload uses, with libnx's exact calling
 * conventions (copied from libnx svc.s). Keeping them here means the payload only
 * needs libnx *headers*, never the libnx library or any of its runtime. */
.macro SVC_BEGIN name
    .section .text.\name, "ax", %progbits
    .global \name
    .type \name, %function
    .align 2
\name:
.endm
.macro SVC_END name
    .size \name, . - \name
.endm

SVC_BEGIN svcSleepThread
    svc 0x0B
    ret
SVC_END svcSleepThread

SVC_BEGIN svcCreateThread
    str x0, [sp, #-16]!
    svc 0x08
    ldr x2, [sp], #16
    str w1, [x2]
    ret
SVC_END svcCreateThread

SVC_BEGIN svcStartThread
    svc 0x09
    ret
SVC_END svcStartThread

SVC_BEGIN svcCloseHandle
    svc 0x16
    ret
SVC_END svcCloseHandle

SVC_BEGIN svcConnectToNamedPort
    str x0, [sp, #-16]!
    svc 0x1F
    ldr x2, [sp], #16
    str w1, [x2]
    ret
SVC_END svcConnectToNamedPort

SVC_BEGIN svcSendSyncRequest
    svc 0x21
    ret
SVC_END svcSendSyncRequest

SVC_BEGIN svcAcceptSession
    str x0, [sp, #-16]!
    svc 0x41
    ldr x2, [sp], #16
    str w1, [x2]
    ret
SVC_END svcAcceptSession

SVC_BEGIN svcReplyAndReceive
    str x0, [sp, #-16]!
    svc 0x43
    ldr x2, [sp], #16
    str w1, [x2]
    ret
SVC_END svcReplyAndReceive
