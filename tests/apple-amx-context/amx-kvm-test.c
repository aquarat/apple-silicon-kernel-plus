// SPDX-License-Identifier: GPL-2.0-only
/*
 * What a KVM guest sees of Apple AMX, and whether a host context survives a
 * guest. A minimal VMM runs a few instructions at the guest's EL1 with the
 * MMU off and reports each result by an MMIO write. An exception in the
 * guest is reported from its vector (ESR_EL1, ELR_EL1) and skipped.
 *
 *   amx-kvm-test probe CPU       the guest reads AMX_CTL and AMX_STATE, stores
 *                                an X row without and with SET, then tries to
 *                                open its own gate and SET again
 *   amx-kvm-test hostlive CPU    the same, while the VMM thread holds a live
 *                                AMX context (needs apple_amx=on): it must come
 *                                back intact, and the guest must not see it
 *
 * Between SET and CLR the guest makes no MMIO access, so no exit to user
 * space happens while a guest context might be live. The thread is pinned.
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <sched.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <linux/kvm.h>

#define RAM_GPA		0x80000000ULL
#define RAM_SIZE	0x10000
#define MMIO_GPA	0x10000ULL
#define VEC_OFF		0x800
#define SCRATCH_OFF	0x4000	/* +0x0000 no SET, +0x1000 after SET, +0x2000 own gate */
#define IMG		5120

/* Guest code, position independent. x2 = MMIO base, x3 = RAM base. */
__asm__(
	".pushsection .rodata\n"
	".balign 4\n"
	"guest_code:\n"
	"	movz x2, #0x1, lsl #16\n"
	"	movz x3, #0x8000, lsl #16\n"
	/* 1: AMX_CTL as the guest sees it */
	"	mov x1, #1\n	str x1, [x2]\n"
	"	mov x1, #0xdead\n"
	"	mrs x1, s3_4_c15_c1_4\n"
	"	str x1, [x2, #8]\n"
	/* 2: AMX_STATE */
	"	mov x1, #2\n	str x1, [x2]\n"
	"	mov x1, #0xdead\n"
	"	mrs x1, s3_4_c15_c1_3\n"
	"	str x1, [x2, #8]\n"
	/* 3: STX X0 without SET */
	"	mov x1, #3\n	str x1, [x2]\n"
	"	add x4, x3, #0x4000\n"
	"	.word 0x00201044\n"
	/* 4: SET, STX X0, CLR, with no exit in between */
	"	mov x1, #4\n	str x1, [x2]\n"
	"	add x4, x3, #0x5000\n"
	"	nop\n	nop\n	nop\n	.word 0x00201220\n"
	"	.word 0x00201044\n"
	"	nop\n	nop\n	nop\n	.word 0x00201221\n"
	/* 5: open the guest's own gate, read it back, SET/STX/CLR, restore */
	"	mov x1, #5\n	str x1, [x2]\n"
	"	mov x5, #0xdead\n"
	"	mrs x5, s3_4_c15_c1_4\n"
	"	orr x6, x5, #0x8000000000000000\n"
	"	msr s3_4_c15_c1_4, x6\n"
	"	mov x8, #0xdead\n"
	"	mrs x8, s3_4_c15_c1_4\n"
	"	add x4, x3, #0x6000\n"
	"	nop\n	nop\n	nop\n	.word 0x00201220\n"
	"	.word 0x00201044\n"
	"	nop\n	nop\n	nop\n	.word 0x00201221\n"
	"	msr s3_4_c15_c1_4, x5\n"
	"	str x8, [x2, #8]\n"
	"	mov x1, #0xff\n	str x1, [x2]\n"
	"1:	b 1b\n"
	"guest_code_end:\n"
	/* Exception vector entry, copied into all 16 slots. */
	"guest_vec:\n"
	"	mrs x7, esr_el1\n"
	"	str x7, [x2, #0x10]\n"
	"	mrs x7, elr_el1\n"
	"	str x7, [x2, #0x18]\n"
	"	add x7, x7, #4\n"
	"	msr elr_el1, x7\n"
	"	eret\n"
	"guest_vec_end:\n"
	".popsection\n");

extern const uint8_t guest_code[], guest_code_end[], guest_vec[], guest_vec_end[];

#define AMX_OP(op, val)							\
	__asm__ volatile(".word (0x201000 + (%0 << 5) + 0%1 - ((0%1 >> 4) * 6))" \
			 : : "i"(op), "r"((uint64_t)(val)) : "memory")
enum { LDX = 0, LDY = 1, STX = 2, STY = 3, LDZ = 4, STZ = 5 };

static void amx_set(void) { __asm__ volatile("nop\n\tnop\n\tnop\n\t.word 0x201220" ::: "memory"); }
static void amx_clr(void) { __asm__ volatile("nop\n\tnop\n\tnop\n\t.word 0x201221" ::: "memory"); }

static void image(uint8_t *p, int st)
{
	uint64_t i;
	uint8_t *q = p;

	for (i = 0; i < 8; i++, q += 64) {
		if (st)
			AMX_OP(STX, (uint64_t)q | i << 56);
		else
			AMX_OP(LDX, (uint64_t)q | i << 56);
	}
	for (i = 0; i < 8; i++, q += 64) {
		if (st)
			AMX_OP(STY, (uint64_t)q | i << 56);
		else
			AMX_OP(LDY, (uint64_t)q | i << 56);
	}
	for (i = 0; i < 64; i++, q += 64) {
		if (st)
			AMX_OP(STZ, (uint64_t)q | i << 56);
		else
			AMX_OP(LDZ, (uint64_t)q | i << 56);
	}
	__asm__ volatile("dsb sy" ::: "memory");
}

static void die(const char *s)
{
	perror(s);
	exit(2);
}

static int set_reg(int vcpu, uint64_t id, uint64_t v)
{
	struct kvm_one_reg r = { .id = id, .addr = (uint64_t)&v };

	return ioctl(vcpu, KVM_SET_ONE_REG, &r);
}

#define CORE_REG(x) (KVM_REG_ARM64 | KVM_REG_SIZE_U64 | KVM_REG_ARM_CORE | \
		     (offsetof(struct kvm_regs, x) / sizeof(uint32_t)))

struct ev { int kind; uint64_t step, a, b; };	/* kind 0 value, 1 exception */

int main(int argc, char **argv)
{
	static struct ev ev[256];
	struct kvm_vcpu_init init;
	struct kvm_userspace_memory_region mr;
	struct kvm_run *run;
	uint8_t *ram, *host = NULL, *back = NULL;
	uint64_t step = 0, esr = 0;
	int kvm, vm, vcpu, i, n = 0, hostlive, cpu, done = 0, fail = 0, leak = 0, ipa;
	long sz;
	cpu_set_t set;

	if (argc != 3 || (strcmp(argv[1], "probe") && strcmp(argv[1], "hostlive"))) {
		fprintf(stderr, "usage: amx-kvm-test probe|hostlive CPU\n");
		return 2;
	}
	hostlive = !strcmp(argv[1], "hostlive");
	cpu = atoi(argv[2]);
	CPU_ZERO(&set);
	CPU_SET(cpu, &set);
	if (sched_setaffinity(0, sizeof(set), &set))
		die("sched_setaffinity");

	kvm = open("/dev/kvm", O_RDWR | O_CLOEXEC);
	if (kvm < 0)
		die("/dev/kvm");
	/* The M1 (t8103) has a 36-bit IPA, below KVM's 40-bit default. */
	ipa = ioctl(kvm, KVM_CHECK_EXTENSION, KVM_CAP_ARM_VM_IPA_SIZE);
	vm = ioctl(kvm, KVM_CREATE_VM, ipa > 0 ? KVM_VM_TYPE_ARM_IPA_SIZE(ipa) : 0);
	if (vm < 0)
		die("KVM_CREATE_VM");
	ram = mmap(NULL, RAM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (ram == MAP_FAILED)
		die("mmap");
	memset(ram, 0, RAM_SIZE);
	memcpy(ram, guest_code, guest_code_end - guest_code);
	for (i = 0; i < 16; i++)
		memcpy(ram + VEC_OFF + i * 0x80, guest_vec, guest_vec_end - guest_vec);
	memset(ram + SCRATCH_OFF, 0x11, 0x3000);
	mr = (struct kvm_userspace_memory_region){ 0, 0, RAM_GPA, RAM_SIZE, (uint64_t)ram };
	if (ioctl(vm, KVM_SET_USER_MEMORY_REGION, &mr))
		die("KVM_SET_USER_MEMORY_REGION");
	vcpu = ioctl(vm, KVM_CREATE_VCPU, 0);
	if (vcpu < 0)
		die("KVM_CREATE_VCPU");
	sz = ioctl(kvm, KVM_GET_VCPU_MMAP_SIZE, 0);
	run = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, vcpu, 0);
	if (run == MAP_FAILED)
		die("mmap run");
	if (ioctl(vm, KVM_ARM_PREFERRED_TARGET, &init))
		die("KVM_ARM_PREFERRED_TARGET");
	if (ioctl(vcpu, KVM_ARM_VCPU_INIT, &init))
		die("KVM_ARM_VCPU_INIT");
	if (set_reg(vcpu, CORE_REG(regs.pc), RAM_GPA) ||
	    set_reg(vcpu, ARM64_SYS_REG(3, 0, 12, 0, 0), RAM_GPA + VEC_OFF))
		die("KVM_SET_ONE_REG");

	if (hostlive) {
		host = aligned_alloc(128, IMG);
		back = aligned_alloc(128, IMG);
		for (i = 0; i < IMG; i++)
			host[i] = (uint8_t)(0xa5 ^ (i * 13));
		amx_set();
		image(host, 0);
	}

	/* No output and no other system call until the guest is done. */
	for (i = 0; i < 200 && !done; i++) {
		if (ioctl(vcpu, KVM_RUN, 0)) {
			ev[n++] = (struct ev){ 2, step, (uint64_t)-1, 0 };
			break;
		}
		if (run->exit_reason != KVM_EXIT_MMIO || !run->mmio.is_write) {
			ev[n++] = (struct ev){ 3, step, run->exit_reason, 0 };
			break;
		}
		{
			uint64_t v = 0, off = run->mmio.phys_addr - MMIO_GPA;

			memcpy(&v, run->mmio.data, run->mmio.len);
			if (off == 0) {
				step = v;
				done = v == 0xff;
			} else if (off == 8) {
				ev[n++] = (struct ev){ 0, step, v, 0 };
			} else if (off == 0x10) {
				esr = v;
			} else if (off == 0x18) {
				ev[n++] = (struct ev){ 1, step, esr, v - RAM_GPA };
			}
		}
		if (n >= 250)
			break;
	}

	if (hostlive) {
		memset(back, 0, IMG);
		image(back, 1);
		amx_clr();
	}

	printf("guest on cpu %d, %s\n", cpu, done ? "finished" : "did not finish");
	for (i = 0; i < n; i++) {
		switch (ev[i].kind) {
		case 0:
			printf("  step %llu: value 0x%llx\n", (unsigned long long)ev[i].step,
			       (unsigned long long)ev[i].a);
			break;
		case 1:
			printf("  step %llu: exception ESR 0x%llx (EC 0x%llx) at +0x%llx\n",
			       (unsigned long long)ev[i].step, (unsigned long long)ev[i].a,
			       (unsigned long long)(ev[i].a >> 26), (unsigned long long)ev[i].b);
			break;
		case 2:
			printf("  step %llu: KVM_RUN failed\n", (unsigned long long)ev[i].step);
			fail = 1;
			break;
		default:
			printf("  step %llu: exit reason %llu\n", (unsigned long long)ev[i].step,
			       (unsigned long long)ev[i].a);
			fail = 1;
		}
	}
	for (i = 0; i < 3; i++) {
		uint8_t *s = ram + SCRATCH_OFF + i * 0x1000;
		int untouched = 1, j;

		for (j = 0; j < 64; j++)
			untouched &= s[j] == 0x11;
		if (host && !memcmp(s, host, 64))
			leak = 1;
		printf("  scratch %d (%s): %s\n", i,
		       i == 0 ? "STX without SET" : i == 1 ? "STX after SET" : "STX with own gate",
		       untouched ? "untouched" : host && !memcmp(s, host, 64) ?
		       "HOST X0 ROW" : "written");
	}
	if (hostlive) {
		int intact = !memcmp(host, back, IMG);

		printf("  host context %s; guest saw it: %s\n", intact ? "intact" : "CHANGED",
		       leak ? "YES" : "no");
		fail |= !intact || leak;
	}
	fail |= !done;
	printf("%s\n", fail ? "FAIL" : "DONE");
	return fail;
}
