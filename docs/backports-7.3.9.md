# Five fixes from 7.3.9 (backports, 0090-0094)

| | |
|---|---|
| patches | `packages/kernel/patches/0090` to `0094` |
| package | `kernel`, 7.3.8 `plus2` |
| upstream | all five are in mainline and in kernel.org's 7.3.9; none is in 7.3.8, the Asahi tree at `8e06d4a23bae` or Fedora's 7.3.8-200 patch |
| drop | at the move to 7.3.9 or later; they stop applying there |
| pull requests | #60 |

kernel.org's 7.3.9 came out before Asahi had a tree based on it. These are
the fixes from it that matter most on a machine that runs containers and
other people's code. Patches 0090 and up are reserved for such backports.

## What they fix

| patch | mainline | 7.3.9 | problem |
|---|---|---|---|
| 0090 | `80a141905909` | `8e14e5042079` | **tls:** data sent after a `splice()` into a kernel TLS socket could be written into the spliced pages. Those can be the page cache of a file the caller may only read, so an unprivileged user could change what others read from that file |
| 0091 | `bcf94025ade6` | `ed5b9a1a1529` | **signal:** `kill()` of a process while one of its other threads is in `execve()` could loop forever with interrupts off and lock up the machine |
| 0092 | `f6ed0f2a0304` | `79847d205582` | **mm, list_lru:** NULL dereference when a cgroup is removed while one of its large folios is being set up |
| 0093 | `9436a736a148` | `05eaf7e92195` | **mm, MGLRU:** a page could stay on the list of a freed cgroup when two nested cgroups go away one after the other, such as a container and its pod; list corruption later |
| 0094 | `af6737b90668` | `f480004671bd` | **af_key:** use after free and double free when dumping IPsec policies while they are migrated; reachable from a user namespace |

0090 needs the `tls` module. Loading it on demand takes `CAP_NET_ADMIN`
outside any user namespace, so a machine that does not use kernel TLS is not
exposed until something privileged loads it. Opening a `PF_KEY` socket loads
`af_key` without privileges.

## How they were chosen and checked

The patches are the 7.3.9 versions, with their authors, dates and tags; only
the note with both commit ids is added. For each:

- it applies to this project's tree without offsets or fuzz, and needs no
  other commit;
- mainline has no later commit that names it in a `Fixes:` tag (18 December
  2026).

linux-next has a successor for 0091: it changes `next_thread()` itself and
then reverts the simple fix as no longer needed. 7.3.9 has the simple fix,
so that is what is carried here.

Considered and left out:

- `c2cadfee5c78` (xfrm reference count underflow) does not apply to 7.3.8 on
  its own.
- Mainline `642abe844867` (`list_lru` of a cgroup whose id was reused) is a
  different bug in the same file as 0092. It is not in 7.3.9.

## Testing

Compile-tested with the rest of the kernel
([kernel-7.3.8-rebase.md](kernel-7.3.8-rebase.md#build-checks)). The bugs were
not reproduced here, with or without the patches.
