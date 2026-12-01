# Honeykrisp: colour rasterization-order attachment access (mesa-honeykrisp-plus)

| | |
|---|---|
| commits | github.com/aquarat/mesa branch `honeykrisp-plus`: `89669deebc5` (asahi/hk: implement ordered colour attachment access through eMRT), `d35855b7c24` (asahi/hk: refresh ordered access when binding pipelines); first written as `30a943fc91b` and `f086df291d1` on `reims-hk-roa` (Mesa 26.3.0-devel base) |
| package | `mesa-honeykrisp-plus` ([packages/mesa-honeykrisp-plus](../packages/mesa-honeykrisp-plus/README.md)), from 26.3.0~devel^20261201gitf086df2 (now 27.0.0~devel^20261201git574163f) |
| user | Reims ([aquarat/reims-vgpu](https://github.com/aquarat/reims-vgpu), `README.asahi.md`), through metal2vulkan |
| pull requests | the package switch in this repository (see the package changelog); the Mesa commits are on the fork's branch, not a Mesa merge request |

## What it does

Exposes `rasterizationOrderColorAttachmentAccess` of
`VK_EXT_rasterization_order_attachment_access` on Honeykrisp and honours
it: a fragment that reads a colour attachment as an input attachment, in a
pipeline and subpass flagged for rasterization order, sees the colour
written by every earlier overlapping fragment of the same pixel or sample,
including fragments of the same draw.

- On the first ordered draw of a rendering instance, the tilebuffer is
  published to the attachments in memory, and colour attachments stay in
  memory (the existing eMRT path) for the rest of that instance.
- The fragment prolog waits for older overlapping fragments before the
  read; the eMRT epilog fences its writes before thread termination releases
  the pixel fence.
- Binding a pipeline replaces the ordering state (not accumulates it), and
  the fragment link is refreshed when the flags change, even if the new
  pipeline shares the compiled fragment shader.

Depth and stencil ordering are not advertised.

## Why

Metal's framebuffer fetch (`[[color(n)]]` inputs) guarantees the value
written by earlier fragments, in primitive order. A macOS 26 guest's iOS
simulator draws about four passes per run that fetch a two-sample sRGB
colour attachment with depth and resolve it in the same pass. Reims refused
them (`multisample_resolve_shape_unsupported`) because Honeykrisp reported
`rasterizationOrderColorAttachmentAccess = false`: Honeykrisp input
attachments read image memory while ordinary colour outputs stay in the
tilebuffer, so overlapping primitives of one draw read stale values. Sample
interlock (which the branch also has) orders shader bodies, not the
fixed-function tilebuffer stores after them.

## Design and alternatives

- Ordering costs only where a pipeline asks for it: unflagged pipelines keep
  the tilebuffer path.
- Not enough on its own: a subpass self-dependency with barriers between
  draws, which works across draws (a standalone probe showed it) but does
  not order primitives within one draw.

## Testing

On an M1 Max MacBook Pro, Fedora Asahi 44:

- A standalone Vulkan program: overlapping triangles in one draw, each
  reading the colour input and adding to it. Without the flag the result is
  0.0625 instead of 0.5 on all 1,024 pixels at 1 and 2 samples; with it,
  float and sRGB attachments, with depth and resolve, pass at 1, 2 and 4
  samples, through render passes and dynamic rendering.
- Ordered/unordered/ordered pipeline switching at 1, 2 and 4 samples; a
  state-copy regression fails before `f086df291d1` and passes after it.
- dEQP-VK rasterization-order attachment access cases: 96 pass, 184
  unsupported (depth/stencil and others), none fail.
- Reims with metal2vulkan's per-sample fetch variant: three macOS guest UI
  runs had no multisample refusals (two passed the UI test; the third hit a
  missed tap also seen without this change), and the login window was
  complete. The `f086df291d1` follow-up was checked with a further UI and
  login run of Reims f2ee41c6 (UI test passed, no multisample refusals,
  login window complete; 036bd97 differs from it only in documentation).
- Rebased onto `coopmat-27` in `honeykrisp-plus` (`574163f607d1`): the
  same dEQP case (96 pass, 184 unsupported, 0 fail), Reims' GPU suites, and
  a macOS guest UI run with no multisample refusals and a complete login
  window.

## Limitations and open items

- Depth/stencil rasterization-order access is not implemented.
- The first ordered draw keeps colour in memory for the rest of the
  rendering instance, which costs bandwidth in those passes.
- Multisampled MRT fetch is still refused by Reims.

## Hardware

M1 and M2 GPUs, as Mesa's Asahi driver (tested on M1 Max).

## Upstream status and provenance

Not submitted to Mesa. This project's work, written with an AI coding
agent from Mesa's own source (the existing eMRT and interlock paths); no
Apple code or documentation beyond the public Vulkan and Metal
specifications. MIT, Mesa's licence (LICENSING.md). Asahi Linux does not
accept generative-AI material ([policy](https://asahilinux.org/llm-policy/)),
so it would need a clean reimplementation to go upstream there.
