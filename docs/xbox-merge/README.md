# Renderer changes for the Series S GPU (work in progress, does not build yet)

The console's GPU driver (Mesa Dozen) has no sparse buffers, buffer device addresses or subgroup size
control. This renderer needs the first two. Cosmo/gow3_xbox (GPL-2.0, Devran Cosmo Uenal) solved this for
a sibling of the same renderer: ordinary buffers plus a logical page table that shaders read.

- Source: https://github.com/Cosmo/gow3_xbox, `git diff 9749bd5 fe8c66e -- gpu`, paths and names adapted.
- Applied here: every piece that fits. The `.rej` files in this folder are the pieces that did not.
- `dense_buffers.cpp`, `descriptor_fallback.*`: the reference's files, not in the build yet.

Remaining: place the `.rej` pieces, supply the platform functions they call (app memory use, paging),
leave out what is specific to God of War III, build.
