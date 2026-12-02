//(c) uARM project    https://github.com/uARM-Palm/uARM    uARM@dmitry.gr

#ifndef _MMU_H_
#define _MMU_H_

#include "arm_diagnostic.h"
#include <cstdint>

#include "mem.h"

struct ArmMmu;

typedef uint64_t MMUTranslateResult;

#define MMU_TRANSLATE_RESULT_OK(x) (!(x & (1ull << 63)))
#define MMU_TRANSLATE_RESULT_CACHEABLE(x) (x & (1ull << 62))
#define MMU_TRANSLATE_RESULT_BUFFERABLE(x) (x & (1ull << 61))
#define MMU_TRANSLATE_RESULT_XSCALE_X(x) (x & (1ull << 60))
#define MMU_TRANSLATE_RESULT_PA(x) ((uint32_t)x)
#define MMU_TRANSLATE_RESULT_FSR(x) ((uint8_t)((x >> 32) & 0xff))

#define MMU_DISABLED_TTP 0xFFFFFFFFUL

#define MMU_MAPPING_CACHEABLE 0x0001

struct ArmMmu *mmuInit(struct ArmMem *mem, bool xscaleMode);
void mmuReset(struct ArmMmu *mmu);

MMUTranslateResult mmuTranslate(struct ArmMmu *mmu, uint32_t va, bool priviledged, bool write);

bool mmuIsOn(struct ArmMmu *mmu);
// The Z22 SPL uses ARM920T cache controls outside the documented boot sequence.
void mmuSetArm920Z22BootCompatibility(ArmMmu*, bool);
bool mmuArm920Z22BootCompatibility(const ArmMmu*);

MMUTranslateResult mmuTranslateInspect(ArmMmu*, uint32_t, bool write);
// Moves on with every TLB flush, which every mapping change (TTB, MMU on or off, TLB
// maintenance, reset, load) goes through.
uint32_t mmuFlushCount(const struct ArmMmu *mmu);
// Whether a live TLB entry answers va (MMU on).
bool mmuTlbLive(const struct ArmMmu *mmu, uint32_t va);
// The JIT's code pages, a byte per 4 KB MVA page (null for none): a walk that makes the TLB entries of a page
// whose byte is set live is counted. mmuWatchedFills gives the count and, in *pages, the last 8 of those
// fills by count & 7, each as its first page | (pages - 1) << 20; a count that moved on by more than 8 lost
// some (a state load moves it on by 9).
void mmuSetFillWatch(struct ArmMmu *mmu, const uint8_t *pages);
uint32_t mmuWatchedFills(const struct ArmMmu *mmu, const uint32_t **pages);
MMUTranslateResult mmuTranslateInspectAccess(ArmMmu*, uint32_t, bool privileged, bool write);
// A 4 KB page the TLB doesn't hold (a small page with a different AP for each 1 KB subpage): whether every
// subpage allows the access and maps to the same physical 4 KB page with the same C and B. Walks the tables
// without caching anything.
bool mmuPageWhollyAllowed(ArmMmu*, uint32_t va, bool privileged, bool write);

// The translation of a code address for the JIT's code map (as mmuTranslateInspect), and in
// access its 4K page's domain and the AP of each 1K subpage, for mmuAccessReadable:
// AP of subpage k in bits 2k-2k+1, the domain in bits 8-11, bit 12 + k set when subpage k
// has no mapping. MMU_ACCESS_ANY with the MMU off.
#define MMU_ACCESS_ANY 0x10000u
MMUTranslateResult mmuTranslateCodeAccess(ArmMmu*, uint32_t va, uint32_t* access);
// The page table words mmuTranslateCodeAccessMemo's last walk for a page read, by host and physical address,
// with their values and what the walk gave. The walk depends on the TTB and those words alone. walks counts
// the walks recorded; tlb says the last call was answered by a live TLB entry, without the memo.
struct MmuCodeWalkMemo {
    uint32_t ttb = 0, access = 0;
    MMUTranslateResult result = 0;
    uint32_t walks = 0;
    uint8_t n = 0;  // words held, 0 for none
    bool tlb = false;
    const uint8_t* word[10];
    uint32_t value[10];
    uint32_t pa[10];
};
// mmuTranslateCodeAccess with the same results: a live TLB entry answers as there; otherwise memo's result
// while the TTB and every word it holds are as recorded, or else a walk, recorded in memo when host gives
// the host address of every table word it read (null for one that isn't plain memory).
MMUTranslateResult mmuTranslateCodeAccessMemo(ArmMmu*, uint32_t va, uint32_t* access, MmuCodeWalkMemo* memo,
                                              const uint8_t* (*host)(void*, uint32_t pa), void* ctx);
// Whether reads of every mapped subpage of a page with that access are allowed now in
// this mode.
bool mmuAccessReadable(struct ArmMmu *mmu, uint32_t access, bool privileged);
// A walk of va's page in the tables, never the TLB, with the table words it read recorded in memo (n 0xff when one
// isn't plain memory). access as mmuTranslateCodeAccess gives it. The MMU must be on.
MMUTranslateResult mmuWalkPageMemo(ArmMmu*, uint32_t va, uint32_t* access, MmuCodeWalkMemo* memo,
                                   const uint8_t* (*host)(void*, uint32_t pa), void* ctx);
// The live TLB entry for va's page: its access as mmuTranslateCodeAccess gives it and its physical page. False when
// the TLB doesn't hold the page or the MMU is off.
bool mmuTlbEntryAccess(struct ArmMmu *mmu, uint32_t va, uint32_t *access, uint32_t *pa);
// Whether every subpage of a page with that access is mapped and allows the access now in this mode.
bool mmuAccessWhollyAllows(struct ArmMmu *mmu, uint32_t access, bool privileged, bool write);
// hook(ctx) runs when the TLB, domains, S or R change.
void mmuSetPermHook(struct ArmMmu *mmu, void (*hook)(void *), void *ctx);
uint32_t mmuGetTTP(struct ArmMmu *mmu);
void mmuSetTTP(struct ArmMmu *mmu, uint32_t ttp);
// XScale stale D-cache window (no-ops on other cores). The D-cache is tagged by VA and
// still hits after the MMU goes off, so a c1 write that turns M off while C was on opens
// the window: data accesses then translate through the old page tables, cacheable
// mappings only. A whole D-cache invalidate (c7,c6,0 or c7,c7,0), M on and reset close it.
// c is the C bit the write leaves, mOff whether it turns M off.
void mmuControlWrite(struct ArmMmu *mmu, bool c, bool mOff);
void mmuDcacheInvalidate(struct ArmMmu *mmu);
bool mmuStaleDcacheOpen(const struct ArmMmu *mmu);
// The PA a data access to va gets inside the window: va itself unless the old page tables
// map it cacheable. Never faults.
uint32_t mmuStaleTranslate(struct ArmMmu *mmu, uint32_t va);
// ARM920 TTBR and M changes preserve guest TLB entries until guest maintenance.
void mmuSetTTPArm920(struct ArmMmu *mmu, uint32_t ttp);
// The ARM7 MMU of the ARM710T: fine tables and tiny pages are reserved and fault.
void mmuSetArm710(struct ArmMmu *mmu);

void mmuSetS(struct ArmMmu *mmu, bool on);
void mmuSetR(struct ArmMmu *mmu, bool on);
bool mmuGetS(struct ArmMmu *mmu);
bool mmuGetR(struct ArmMmu *mmu);

uint32_t mmuGetDomainCfg(struct ArmMmu *mmu);
// How a domain's two DACR bits rank: no access (and reserved) below client below manager.
// Each allows everything the ones below it do.
static inline unsigned mmuDomainRank(uint32_t bits) { return bits == 3 ? 2 : bits == 1 ? 1 : 0; }
// The TLB entry for va: its domain << 2 (MMU_DOMAIN_NONE with the MMU off, which allows
// both) and what it allows in this mode while its domain is a client, bit 0 reads and bit 1
// writes. A manager domain allows both, no access and reserved neither. -1 when the TLB
// doesn't hold va.
#define MMU_DOMAIN_NONE 16
#define MMU_DOMAIN_UNKNOWN 17
int mmuPageClientAccess(struct ArmMmu *mmu, uint32_t va, bool privileged);
void mmuSetDomainCfg(struct ArmMmu *mmu, uint32_t val);

void mmuTlbFlush(struct ArmMmu *mmu);
// mmuTlbFlush for the guest's TLB invalidate operations: the tables and TTB stay as they were.
void mmuTlbInvalidate(struct ArmMmu *mmu);

void mmuDump(struct ArmMmu *mmu);  // for calling in GDB :)

template <typename T>
void mmuSave(struct ArmMmu *mmu, T &savestate);

template <typename T>
void mmuLoad(struct ArmMmu *mmu, T &loader);

void mmuEmitDiagnostic(const ArmMmu*, const ArmDiagnosticSink&);
// Registers and the live TLB entries. Apply keeps the saved revision and flush count.
struct Arm920SavedState;
void mmuArm920Capture(const ArmMmu*, Arm920SavedState&);
void mmuArm920Apply(ArmMmu*, const Arm920SavedState&);
#endif
