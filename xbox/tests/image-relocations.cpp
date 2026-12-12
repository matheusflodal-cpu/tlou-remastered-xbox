// SPDX-License-Identifier: GPL-2.0-or-later
// Exercise the packaged C++ inventory on the parsed module-test.inc fixture.
// This is synthetic relocation metadata only. Never jump into image bytes.
#include "../platform/image_relocations.h"
#include <cassert>
#include <cstdio>
#ifdef NDEBUG
#error Assertions must be enabled
#endif

static std::string output;
static void capture(const std::string& line) {
    output+=line;
    output+='\n';
}
static uintptr_t read_slot(const unsigned char* image, size_t offset) {
    uintptr_t slot;
    std::memcpy(&slot,image+offset,sizeof slot);
    return slot;
}

extern "C" void test_image_relocations(unsigned char* image, const TlouBootHeader* header,
        const Segment* ranges, const Reloc* records, const char (*names)[128],
        const uint64_t* bindings, const uint64_t* kinds) {
    TlouBootHeader h=*header;
    assert(h.imports==688 && h.relocs==8 && h.capabilities==1);
    std::vector<Segment> segments(ranges,ranges+h.segments);
    std::vector<Reloc> rel(records,records+h.relocs);
    std::vector<uint64_t> targets(bindings,bindings+h.imports);
    std::vector<uint64_t> types(kinds,kinds+h.imports);
    const auto base=reinterpret_cast<uintptr_t>(image);
    auto apply=[&]() {
        h.relocs=rel.size();
        output.clear();
        return relocate_game_image(image,h,segments,rel,names,targets.data(),types.data(),
                                   0x1000,0x2000,capture);
    };
    auto has=[](const char* s) { return output.find(s)!=std::string::npos; };
    // Neither an earlier write nor a later write may straddle a heap slot.
    // Validation must fail before any image bytes are changed.
    std::vector<unsigned char> before(image,image+h.size);
    for (const auto slot:{528u,544u}) {
        for (int delta=-7;delta<=7;++delta) {
            Reloc collision{static_cast<uint64_t>(int(slot)+delta),0,64,0};
            if (delta<0) rel.insert(rel.begin(),collision);
            else rel.push_back(collision);
            assert(!apply() && has("overlapping heap relocation"));
            assert(!has("inventory:") && !std::memcmp(image,before.data(),h.size));
            rel.assign(records,records+header->relocs);
        }
    }
    // A one-byte no-access segment changes the entire second page.
    // Keep the pointer mapped in the first segment, even across the boundary.
    segments[0].size=8192;
    segments[1]={4096,1,0};
    for (const auto index:{2u,4u}) {
        for (unsigned offset=4089;offset<=4096;++offset) {
            rel[index].target=offset;
            assert(!apply() && has("unreadable heap relocation"));
            assert(!has("inventory:") && !std::memcmp(image,before.data(),h.size));
        }
        rel[index].target=4088;
        assert(!heap_slot_error(segments,rel,names));
        rel[index]=records[index];
    }
    segments.assign(ranges,ranges+h.segments);
    std::puts("PASS: 16 inaccessible heap slots rejected before writes and two readable boundaries");
    // A bad record after both heap slots must leave the whole image untouched.
    targets[673]=28672;
    types[673]=1;
    assert(!apply() && has("FAILED at index 5: native export kind/range mismatch"));
    assert(!std::memcmp(image,before.data(),h.size));
    // The host function must win even if there is a native function too.
    rel.erase(rel.begin()+5); // omit the deliberate data-kind conflict
    rel.push_back({576,1,673,0});
    assert(apply());
    assert(has("Heap trace relocations [673]: host-functions=2 native-functions=0 missing-functions=0 data=0\n"));
    assert(has("inventory: host=6 native=0 mixed=0 pending=1 unreferenced=681 "));
    assert(read_slot(image,528)==tlou_boot_packaged_export(names[673],0));
    assert(read_slot(image,576)==read_slot(image,528));
    assert(read_slot(image,528)!=base+targets[673]);
    assert(!has("Pending import [673]"));
    assert(intact_heap_functions(image,rel,names,capture) && has("verified=3"));
    for (const auto slot:{528u,544u,576u}) {
        for (unsigned byte=0;byte<8;++byte) {
            output.clear();
            image[slot+byte]^=1;
            assert(!intact_heap_functions(image,rel,names,capture));
            assert(has(slot==544?"changed heap function [0]":"changed heap function [673]"));
            assert(!has("verified="));
            image[slot+byte]^=1;
        }
    }
    assert(intact_heap_functions(image,rel,names,capture));
    std::puts("PASS: deferred relocation writes and 24 post-patch heap pointer corruption cases");

    rel.assign(records,records+header->relocs);
    assert(!apply() && has("FAILED at index 5: native export kind/range mismatch"));
    assert(!has("inventory:") && !has("Heap trace relocations"));
    // An eligible native data binding at the same index must not change
    // the function decision. Only the data relocation gets the addend.
    types[673]=2;
    targets[669]=28680;
    types[669]=1;
    assert(apply());
    assert(has("inventory: host=5 native=1 mixed=1 pending=0 unreferenced=681 "));
    assert(read_slot(image,552)==base+28672+9 && read_slot(image,560)==base+28680);
    assert(read_slot(image,528)==tlou_boot_packaged_export(names[673],0));

    h.capabilities=0;
    assert(apply());
    assert(read_slot(image,560)==0x1000+32*669);
    assert(read_slot(image,552)==0x2000+4096*673+9);
    // Finish on the unmodified fixture. C tests call only actual host
    // callbacks via the pointers written by the packaged loader here.
    h=*header;
    targets.assign(bindings,bindings+h.imports);
    types.assign(kinds,kinds+h.imports);
    assert(apply());
    assert(has("Heap trace relocations [673]: host-functions=1 native-functions=0 missing-functions=0 data=1\n"));
    assert(has("inventory: host=5 native=0 mixed=0 pending=2 unreferenced=681 "));
    assert(has("Pending import [673]: NWtTN10cJzE#libSceLibcInternalExt\r\n"));
    assert(has("Pending import [669]: -YTW+qXc3CQ#libkernel\r\n"));
}

#include "../platform/boot_initializers.h"
extern "C" void test_init_plan(TlouInitPlan* plan,unsigned char* image,const TlouBootHeader* h,
        const Segment* ranges,const LinkedModule* modules,uint64_t count) {
    assert(count==2);
    auto prepare=[&](const LinkedModule* records,uint64_t n) {
        return tlou_boot_plan(plan,image,h->size,ranges,h->segments,records,n);
    };
    assert(!prepare(modules,0) && !plan->count);
    assert(!prepare(modules,17) && !plan->count);
    LinkedModule invalid[]={modules[0],modules[1]};
    for (uint64_t offset : {uint64_t(0),uint64_t(8192),h->size,UINT64_MAX}) {
        invalid[1].init=offset;
        assert(!prepare(invalid,count) && !plan->count);
    }
    assert(prepare(modules,count) && plan->count==2);
    for (unsigned i=0;i<count;++i) {
        assert(plan->targets[i].offset==modules[i].init);
        assert(plan->targets[i].entry==image+modules[i].init);
        assert(plan->targets[i].entry!=image+h->entry);
    }
}

#include "image-audit.inc"
