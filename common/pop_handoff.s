! pop_handoff.s - call a payload entry point across a KallistiOS boundary.
!
! int32_t pop_call_payload(void (*entry)(void));
!
! Not a plain function pointer call: the payload returns via _arch_real_exit,
! which restores only SR, VBR, r15 and PR. r8-r14 are callee-saved under the SH
! ABI, so the caller may keep live values there, and the payload's KOS trashes
! them. Symptoms depend on register allocation (e.g. a stale r14 faulting on the
! next _impure_ptr access, a stale r8 corrupting a loop counter).
!
! So save the whole callee-saved set (r8-r14, PR, MACH/MACL, GBR, fr12-fr15,
! FPSCR), call, restore.
!
! Exit code: _arch_real_exit parks it in r8 (mov r4,r8) and normal_exit doesn't
! move it to r0, so read r8 before restoring.

	.text
	.align	2
	.globl	_pop_call_payload
	.type	_pop_call_payload, @function

_pop_call_payload:
	mov.l	r8,@-r15
	mov.l	r9,@-r15
	mov.l	r10,@-r15
	mov.l	r11,@-r15
	mov.l	r12,@-r15
	mov.l	r13,@-r15
	mov.l	r14,@-r15
	sts.l	pr,@-r15
	sts.l	mach,@-r15
	sts.l	macl,@-r15
	stc.l	gbr,@-r15

	! fr12-fr15 are the callee-saved FPU regs. fmov.s needs FPSCR.SZ=0: KOS
	! startup.S sets FPSCR=0x00040000 and the toolchain is __SH4_SINGLE__.
	! FPSCR is pushed last so it's restored first, re-establishing SZ=0
	! before the fmov.s loads.
	fmov.s	fr12,@-r15
	fmov.s	fr13,@-r15
	fmov.s	fr14,@-r15
	fmov.s	fr15,@-r15
	sts.l	fpscr,@-r15

	jsr	@r4
	nop

	! Exit code, before the restore overwrites r8.
	mov	r8,r0

	lds.l	@r15+,fpscr
	fmov.s	@r15+,fr15
	fmov.s	@r15+,fr14
	fmov.s	@r15+,fr13
	fmov.s	@r15+,fr12

	ldc.l	@r15+,gbr
	lds.l	@r15+,macl
	lds.l	@r15+,mach
	lds.l	@r15+,pr
	mov.l	@r15+,r14
	mov.l	@r15+,r13
	mov.l	@r15+,r12
	mov.l	@r15+,r11
	mov.l	@r15+,r10
	mov.l	@r15+,r9
	rts
	mov.l	@r15+,r8

	.size	_pop_call_payload, .-_pop_call_payload
