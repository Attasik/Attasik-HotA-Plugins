#include <windows.h>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include "patcher_x86.hpp"

namespace {
struct HdBindLayout {
    DWORD timestamp;
    unsigned equipPreset;
    unsigned afterUnequip;
    unsigned afterTargetEquip;
    unsigned presetTable;
};

constexpr HdBindLayout kHdBindLayouts[] = {
    {0x6B07267B, 0x19BDE0, 0x19BECF, 0x19BFD2, 0x219748},
    {0x6B2FD9FC, 0x19C070, 0x19C15F, 0x19C262, 0x219744},
};
constexpr DWORD kHdImageSize = 0x11FC000;
constexpr unsigned kBackpack = 0x1D4;
constexpr unsigned kArtifactSize = 8;
constexpr unsigned kPresetSize = 0x98;
constexpr unsigned kPresetCount = 10;
constexpr unsigned kEquipmentSlots[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 18};
constexpr unsigned char kExpectedCode[] = {
    0x8B, 0x4C, 0x24, 0x0C, 0x33, 0xFF, 0x69, 0xC1, 0x98, 0x00, 0x00, 0x00
};
DWORD moduleBase;
const HdBindLayout* hdBindLayout;
wchar_t logPath[MAX_PATH];

struct Artifact {
    int id;
    int subtype;
};

template<class T>
T Read(const unsigned char* address)
{
    T value;
    std::memcpy(&value, address, sizeof value);
    return value;
}

void DumpArtifact(FILE* file, const unsigned char* list, unsigned slot)
{
    const Artifact art = Read<Artifact>(list + slot * kArtifactSize);
    if (art.id != -1)
        std::fprintf(file, " %u=%d/%d", slot, art.id, art.subtype);
}


constexpr unsigned kBackpackSlots = 64;
constexpr unsigned kBackpackCount = kBackpack + kBackpackSlots * kArtifactSize;
constexpr unsigned kEquipmentSize = 19;
constexpr unsigned kMaxArtifacts = 256;
constexpr unsigned kMaxRecipes = 32;
constexpr Artifact kEmpty{-1, 0};
constexpr DWORD kGameMain = 0x699538;
constexpr DWORD kGameArtifactTable = 0x660B68;
constexpr DWORD kGameComboTable = 0x660B6C;
constexpr DWORD kGameSlotMasks = 0x6938E8;
constexpr unsigned kMapExtensionOffset = 0x645D10;
constexpr unsigned kArtifactCountOffset = 0x64606C;
constexpr unsigned kComboMaskSizeOffset = 0x646074;

constexpr unsigned EquipmentMask()
{
    unsigned mask = 0;
    for (unsigned slot : kEquipmentSlots)
        mask |= 1u << slot;
    return mask;
}

bool Equals(Artifact left, Artifact right)
{
    return left.id == right.id && left.subtype == right.subtype;
}

bool HasOrdinarySubtype(Artifact artifact)
{
    return artifact.subtype == -1 || artifact.subtype == 0;
}

bool SameRecipeItem(Artifact left, Artifact right)
{
    return left.id == right.id && HasOrdinarySubtype(left) && HasOrdinarySubtype(right);
}

enum class Match { Exact, RecipeItem };

struct Inventory {
    Artifact worn[kEquipmentSize];
    Artifact backpack[kBackpackSlots];

    unsigned Count(Artifact wanted) const
    {
        unsigned count = 0;
        for (unsigned slot : kEquipmentSlots)
            count += SameRecipeItem(worn[slot], wanted);
        for (Artifact art : backpack)
            count += SameRecipeItem(art, wanted);
        return count;
    }

    Artifact* Find(Artifact wanted, Match match)
    {
        const auto equal = match == Match::Exact ? Equals : SameRecipeItem;
        for (unsigned slot : kEquipmentSlots)
            if (equal(worn[slot], wanted))
                return &worn[slot];
        for (Artifact& art : backpack)
            if (equal(art, wanted))
                return &art;
        return nullptr;
    }

    bool Remove(Artifact wanted, Match match = Match::RecipeItem)
    {
        Artifact* artifact = Find(wanted, match);
        if (!artifact)
            return false;
        *artifact = kEmpty;
        return true;
    }

    unsigned BackpackCount() const
    {
        unsigned count = 0;
        for (Artifact art : backpack)
            count += art.id != -1;
        return count;
    }

    bool HasSpaceForRemainder() const
    {
        unsigned carried = BackpackCount();
        for (unsigned slot : kEquipmentSlots)
            carried += worn[slot].id != -1;
        return carried <= kBackpackSlots;
    }

    bool AddToBackpack(Artifact added)
    {
        for (Artifact& art : backpack) {
            if (art.id == -1) {
                art = added;
                return true;
            }
        }
        return false;
    }
};

struct Component {
    int id;
    unsigned slots;
};

struct Recipe {
    int id;
    unsigned primarySlots;
    bool banned;
    unsigned count;
    Component parts[kEquipmentSize];
};

struct Catalog {
    unsigned count;
    Recipe recipes[kMaxRecipes];

    const Recipe* Find(Artifact artifact) const
    {
        if (HasOrdinarySubtype(artifact)) {
            for (unsigned i = 0; i < count; ++i)
                if (recipes[i].id == artifact.id)
                    return &recipes[i];
        }
        return nullptr;
    }

    bool Contains(Artifact artifact) const
    {
        if (!HasOrdinarySubtype(artifact))
            return false;
        for (unsigned i = 0; i < count; ++i) {
            const Recipe& recipe = recipes[i];
            if (recipe.id == artifact.id)
                return true;
            for (unsigned p = 0; p < recipe.count; ++p)
                if (recipe.parts[p].id == artifact.id)
                    return true;
        }
        return false;
    }
};

struct Changes {
    unsigned assembled;
    unsigned disassembled;
    bool partial;
    bool matchedSubtypes;
};

using Preset = Artifact[kEquipmentSize];

unsigned Requested(const Preset& target, Artifact wanted)
{
    unsigned count = 0;
    for (unsigned slot : kEquipmentSlots)
        count += SameRecipeItem(target[slot], wanted);
    return count;
}

bool Assemble(Inventory& inventory, const Preset& target, const Recipe& recipe)
{
    Inventory planned = inventory;
    for (unsigned i = 0; i < recipe.count; ++i) {
        const Artifact part{recipe.parts[i].id, -1};
        if (planned.Count(part) <= Requested(target, part) || !planned.Remove(part))
            return false;
    }
    if (!planned.AddToBackpack({recipe.id, -1}))
        return false;
    inventory = planned;
    return true;
}

unsigned RequiredSplits(const Inventory& inventory, const Preset& target, const Recipe& recipe)
{
    unsigned splits = 0;
    for (unsigned i = 0; i < recipe.count; ++i) {
        const Artifact part{recipe.parts[i].id, -1};
        const unsigned requested = Requested(target, part);
        const unsigned available = inventory.Count(part);
        if (requested > available && requested - available > splits)
            splits = requested - available;
    }
    return splits;
}

unsigned Disassemble(Inventory& inventory, const Preset& target, const Recipe& recipe,
                     unsigned surplus)
{
    const unsigned splits = RequiredSplits(inventory, target, recipe);
    if (!splits || splits > surplus)
        return 0;

    Inventory planned = inventory;
    for (unsigned n = 0; n < splits; ++n) {
        if (!planned.Remove({recipe.id, -1}))
            return 0;
        for (unsigned i = 0; i < recipe.count; ++i)
            if (!planned.AddToBackpack({recipe.parts[i].id, -1}))
                return 0;
    }
    if (!planned.HasSpaceForRemainder())
        return 0;
    inventory = planned;
    return splits;
}

unsigned ReserveSlot(unsigned& occupied, unsigned allowed)
{
    const unsigned free = allowed & ~occupied;
    if (!free)
        return kEquipmentSize;
    for (unsigned slot : kEquipmentSlots) {
        if (free & (1u << slot)) {
            occupied |= 1u << slot;
            return slot;
        }
    }
    return kEquipmentSize;
}

bool FillPartialPresets(const Inventory& inventory, Preset& desired, const Catalog& catalog)
{
    unsigned occupied = 0;
    const Recipe* missing[kEquipmentSize]{};
    const Recipe* equipped[kEquipmentSize]{};
    unsigned assigned[kMaxRecipes]{};
    for (unsigned slot : kEquipmentSlots) {
        if (desired[slot].id != -1)
            occupied |= 1u << slot;
        const Recipe* recipe = catalog.Find(desired[slot]);
        if (!recipe)
            continue;
        const unsigned index = static_cast<unsigned>(recipe - catalog.recipes);
        if (++assigned[index] <= inventory.Count(desired[slot]))
            equipped[slot] = recipe;
        else if (!recipe->banned)
            missing[slot] = recipe;
    }

    for (unsigned slot : kEquipmentSlots) {
        const Recipe* recipe = equipped[slot];
        if (!recipe)
            continue;
        // The native equip code uses one component's slot category for the
        // combination itself and locks slots for the remaining components.
        bool primaryUsed = false;
        for (unsigned i = 0; i < recipe->count; ++i) {
            const unsigned allowed = recipe->parts[i].slots;
            if (!primaryUsed && allowed == recipe->primarySlots) {
                primaryUsed = true;
                continue;
            }
            ReserveSlot(occupied, allowed);
        }
    }

    bool changed = false;
    for (unsigned slot : kEquipmentSlots) {
        const Recipe* recipe = missing[slot];
        if (!recipe)
            continue;
        unsigned plannedSlots = occupied & ~(1u << slot);
        Preset planned;
        std::memcpy(planned, desired, sizeof planned);
        planned[slot] = kEmpty;

        bool added = false;
        // Prefer the saved combination slot for a component that fits there.
        for (unsigned pass = 0; pass < 2; ++pass) {
            for (unsigned i = 0; i < recipe->count; ++i) {
                const Component& part = recipe->parts[i];
                const Artifact artifact{part.id, -1};
                const bool fitsPrimary = (part.slots & (1u << slot)) != 0;
                if (fitsPrimary != (pass == 0) ||
                    inventory.Count(artifact) <= Requested(planned, artifact))
                    continue;
                const unsigned primary = (1u << slot) & ~plannedSlots;
                const unsigned destination = ReserveSlot(plannedSlots,
                    fitsPrimary && primary ? primary : part.slots);
                if (destination != kEquipmentSize) {
                    planned[destination] = artifact;
                    added = true;
                }
            }
        }
        if (added) {
            occupied = plannedSlots;
            std::memcpy(desired, planned, sizeof desired);
            changed = true;
        }
    }
    return changed;
}

bool MatchPresetSubtypes(Inventory available, Preset& target, const Catalog& catalog)
{
    bool changed = false;
    for (unsigned slot : kEquipmentSlots) {
        Artifact& wanted = target[slot];
        if (!catalog.Contains(wanted) || available.Remove(wanted, Match::Exact))
            continue;
        // HD Mod compares both fields. Match the saved slot to the actual
        // artifact for this keypress, leaving inventory and the saved bind intact.
        Artifact* alternate = available.Find(wanted, Match::RecipeItem);
        if (alternate) {
            wanted.subtype = alternate->subtype;
            *alternate = kEmpty;
            changed = true;
        }
    }
    return changed;
}

Changes PlanBind(Inventory& inventory, Preset& target, const Catalog& catalog)
{
    Changes changes{};
    // Assemble first so that the freed backpack slots are available for splits.
    for (unsigned i = 0; i < catalog.count; ++i) {
        const Recipe& recipe = catalog.recipes[i];
        if (recipe.banned)
            continue;
        const Artifact combo{recipe.id, -1};
        const unsigned wanted = Requested(target, combo);
        while (inventory.Count(combo) < wanted && Assemble(inventory, target, recipe))
            ++changes.assembled;
    }
    for (unsigned i = 0; i < catalog.count; ++i) {
        const Recipe& recipe = catalog.recipes[i];
        if (recipe.banned)
            continue;
        const Artifact combo{recipe.id, -1};
        const unsigned wanted = Requested(target, combo);
        const unsigned carried = inventory.Count(combo);
        if (carried > wanted)
            changes.disassembled += Disassemble(inventory, target, recipe, carried - wanted);
    }
    changes.partial = FillPartialPresets(inventory, target, catalog);
    changes.matchedSubtypes = MatchPresetSubtypes(inventory, target, catalog);
    return changes;
}

constexpr unsigned char kExpectedRestoreCode[] = {0x33, 0xF6, 0x39, 0x75, 0x08, 0x74, 0x57};

const HdBindLayout* FindHdBindLayout(const unsigned char* image)
{
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    const auto* pe = reinterpret_cast<const IMAGE_NT_HEADERS32*>(image + dos->e_lfanew);
    if (pe->OptionalHeader.SizeOfImage != kHdImageSize)
        return nullptr;

    for (const auto& layout : kHdBindLayouts) {
        if (pe->FileHeader.TimeDateStamp == layout.timestamp &&
            std::memcmp(image + layout.afterUnequip, kExpectedCode, sizeof kExpectedCode) == 0 &&
            std::memcmp(image + layout.afterTargetEquip, kExpectedRestoreCode, sizeof kExpectedRestoreCode) == 0)
            return &layout;
    }
    return nullptr;
}

struct TemporaryPreset {
    unsigned char* address;
    Preset original;
};
thread_local TemporaryPreset temporaryPreset{};

const unsigned char* SupportedHotA()
{
    const auto* image = reinterpret_cast<const unsigned char*>(GetModuleHandleW(L"HotA.dll"));
    if (!image || GetModuleHandleW(nullptr) != reinterpret_cast<HMODULE>(0x400000))
        return nullptr;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    const auto* pe = reinterpret_cast<const IMAGE_NT_HEADERS32*>(image + dos->e_lfanew);
    return pe->FileHeader.TimeDateStamp == 0x6ABEA6D4 &&
           pe->OptionalHeader.SizeOfImage == 0x46A4000 ? image : nullptr;
}

struct GameCatalogView {
    const unsigned char* artifacts;
    const unsigned char* combos;
    const unsigned char* bans;
    const unsigned char* slotMasks;
    unsigned artifactCount;
    unsigned comboStride;
};

unsigned ArtifactSlots(const GameCatalogView& tables, unsigned artifact)
{
    const unsigned position = Read<unsigned>(tables.artifacts + artifact * 0x20 + 8);
    if (position >= kEquipmentSize)
        return 0;
    return Read<unsigned>(tables.slotMasks + position * 4) & EquipmentMask();
}

bool BuildCatalog(const GameCatalogView& tables, Catalog& catalog)
{
    if (!tables.artifacts || !tables.combos || !tables.bans || !tables.slotMasks ||
        !tables.artifactCount || tables.artifactCount > kMaxArtifacts ||
        tables.comboStride < 4 + ((tables.artifactCount + 31) / 32) * 4 ||
        tables.comboStride > 4 + kMaxArtifacts / 8 || tables.comboStride % 4)
        return false;

    for (unsigned id = 0; id < tables.artifactCount; ++id) {
        const int index = Read<int>(tables.artifacts + id * 0x20 + 0x14);
        if (index == -1)
            continue;
        if (index < 0 || index >= static_cast<int>(kMaxRecipes) || catalog.count == kMaxRecipes)
            return false;
        const auto* entry = tables.combos + index * tables.comboStride;
        if (Read<unsigned>(entry) != id)
            return false;

        Recipe recipe{};
        recipe.id = static_cast<int>(id);
        recipe.primarySlots = ArtifactSlots(tables, id);
        recipe.banned = tables.bans[index] != 0;
        if (!recipe.primarySlots)
            return false;
        bool hasPrimary = false;
        for (unsigned part = 0; part < tables.artifactCount; ++part) {
            const auto bits = Read<unsigned>(entry + 4 + (part / 32) * 4);
            if (!(bits & (1u << (part % 32))))
                continue;
            const unsigned slots = ArtifactSlots(tables, part);
            if (!slots || recipe.count == kEquipmentSize || part == id ||
                Read<int>(tables.artifacts + part * 0x20 + 0x18) != index)
                return false;
            recipe.parts[recipe.count++] = {static_cast<int>(part), slots};
            hasPrimary |= slots == recipe.primarySlots;
        }
        if (recipe.count < 2 || !hasPrimary)
            return false;
        catalog.recipes[catalog.count++] = recipe;
    }
    return catalog.count != 0;
}

bool LoadGameCatalog(Catalog& catalog)
{
    const auto* hotaImage = SupportedHotA();
    if (!hotaImage)
        return false;
    const auto* main = *reinterpret_cast<const unsigned char* const*>(kGameMain);
    const auto offset = Read<unsigned>(hotaImage + kMapExtensionOffset);
    if (!main || !offset || offset >= 0x1000000)
        return false;
    const auto* const* map = Read<const unsigned char* const*>(main + offset);
    return map && BuildCatalog({
        *reinterpret_cast<const unsigned char* const*>(kGameArtifactTable),
        *reinterpret_cast<const unsigned char* const*>(kGameComboTable),
        *map,
        reinterpret_cast<const unsigned char*>(kGameSlotMasks),
        Read<unsigned>(hotaImage + kArtifactCountOffset),
        Read<unsigned>(hotaImage + kComboMaskSizeOffset) + 4
    }, catalog);
}

Changes PrepareArtifacts(unsigned char* previous, unsigned char* hero, unsigned char* target)
{
    Catalog catalog{};
    if (temporaryPreset.address || !LoadGameCatalog(catalog))
        return {};

    Inventory inventory;
    Preset desired;
    std::memcpy(inventory.worn, previous, sizeof inventory.worn);
    std::memcpy(inventory.backpack, hero + kBackpack, sizeof inventory.backpack);
    std::memcpy(desired, target, sizeof desired);
    if (hero[kBackpackCount] != inventory.BackpackCount())
        return {};

    const Changes changes = PlanBind(inventory, desired, catalog);
    if (changes.assembled || changes.disassembled) {
        std::memcpy(previous, inventory.worn, sizeof inventory.worn);
        std::memcpy(hero + kBackpack, inventory.backpack, sizeof inventory.backpack);
        hero[kBackpackCount] = static_cast<unsigned char>(inventory.BackpackCount());
    }
    if (changes.partial || changes.matchedSubtypes) {
        temporaryPreset.address = target;
        std::memcpy(temporaryPreset.original, target, sizeof desired);
        std::memcpy(target, desired, sizeof desired);
    }
    return changes;
}

int __stdcall RestorePreset(LoHook*, HookContext*)
{
    if (temporaryPreset.address) {
        std::memcpy(temporaryPreset.address, temporaryPreset.original,
                    sizeof temporaryPreset.original);
        temporaryPreset.address = nullptr;
    }
    return EXEC_DEFAULT;
}

int __stdcall LogAfterUnequip(LoHook*, HookContext* context)
{
    auto* stack = reinterpret_cast<unsigned char*>(context->esp);
    const unsigned index = Read<unsigned>(stack + 0x0C);
    if (index >= kPresetCount)
        return EXEC_DEFAULT;

    auto* hero = reinterpret_cast<unsigned char*>(context->ebx);
    const auto* frame = reinterpret_cast<const unsigned char*>(context->ebp);
    auto* target = reinterpret_cast<unsigned char*>(
        moduleBase + hdBindLayout->presetTable + index * kPresetSize);
    Changes changes{};
    // Slot 0 is HD Mod's undo. Shift changes the game's fallback equip order.
    if (index < 9 && Read<int>(frame + 8) != 0)
        changes = PrepareArtifacts(stack + 0x14, hero, target);

    FILE* file = nullptr;
    if (_wfopen_s(&file, logPath, L"a") != 0)
        return EXEC_DEFAULT;

    std::fprintf(file, "\nkey=%u index=%u stage=after_unequip assembled=%u disassembled=%u partial=%u matched_subtypes=%u\n",
                 index == 9 ? 0 : index + 1, index, changes.assembled,
                 changes.disassembled, static_cast<unsigned>(changes.partial),
                 static_cast<unsigned>(changes.matchedSubtypes));

    std::fputs("target:", file);
    for (unsigned slot : kEquipmentSlots)
        DumpArtifact(file, target, slot);
    std::fputs("\nprevious_equipment:", file);
    for (unsigned slot : kEquipmentSlots)
        DumpArtifact(file, stack + 0x14, slot);
    std::fputs("\nbackpack:", file);
    for (unsigned slot = 0; slot < 64; ++slot)
        DumpArtifact(file, hero + kBackpack, slot);
    std::fputs("\n", file);
    std::fclose(file);
    return EXEC_DEFAULT;
}

bool BuildLogPath(HMODULE self)
{
    const DWORD length = GetModuleFileNameW(self, logPath, MAX_PATH);
    if (!length || length >= MAX_PATH)
        return false;
    wchar_t* slash = wcsrchr(logPath, L'\\');
    return slash && wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - logPath),
                            L"ArtifactBindTrace.log") == 0;
}

void WriteStatus(const char* status);

void StartUpdateCheck(HMODULE self)
{
    wchar_t executable[MAX_PATH];
    const DWORD length = GetModuleFileNameW(self, executable, MAX_PATH);
    if (!length || length >= MAX_PATH)
        return;
    wchar_t* slash = wcsrchr(executable, L'\\');
    if (!slash || wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - executable),
                          L"Uninstall-H3_bind.exe") != 0)
        return;
    const DWORD attributes = GetFileAttributesW(executable);
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY))
    {
        WriteStatus("updater executable unavailable");
        return;
    }
    wchar_t arguments[MAX_PATH + 48];
    if (swprintf_s(arguments, L"\"%ls\" --auto %lu", executable, GetCurrentProcessId()) < 0)
        return;
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION child{};
    if (CreateProcessW(executable, arguments, nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                       nullptr, nullptr, &startup, &child)) {
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
        WriteStatus("updater process started");
    } else {
        char error[80];
        sprintf_s(error, "updater process could not start (Windows error %lu)", GetLastError());
        WriteStatus(error);
    }
}

void WriteStatus(const char* status)
{
    FILE* file = nullptr;
    if (_wfopen_s(&file, logPath, L"a") == 0) {
        std::fprintf(file, "\nArtifactBindTrace: %s\n", status);
        std::fclose(file);
    }
}

constexpr DWORD kTownKeyHandler = 0x5D4CEA;
constexpr unsigned char kExpectedTownKey[] = {0x8B, 0x76, 0x04, 0x83, 0xFE, 0x39};
constexpr DWORD kTownManager = 0x69954C;

int __stdcall HandleTownBind(LoHook*, HookContext* context)
{
    const auto* message = reinterpret_cast<const unsigned char*>(context->esi);
    const unsigned key = Read<unsigned>(message + 4);
    if (key < 2 || key > 10 || (GetKeyState(VK_CONTROL) & 0x8000) ||
        (GetKeyState(VK_SHIFT) & 0x8000) || (GetKeyState(VK_MENU) & 0x8000))
        return EXEC_DEFAULT;

    auto* manager = reinterpret_cast<unsigned char*>(context->ebx);
    if (manager != *reinterpret_cast<unsigned char* const*>(kTownManager))
        return EXEC_DEFAULT;
    const auto* dialog = Read<const unsigned char*>(manager + 0x118);
    const auto* town = Read<const unsigned char*>(manager + 0x38);
    if (!town || !dialog || Read<const void*>(dialog + 8))
        return EXEC_DEFAULT;

    const int garrison = Read<int>(town + 0x0C);
    const int visitor = Read<int>(town + 0x10);
    if ((garrison >= 0) == (visitor >= 0))
        return EXEC_DEFAULT;

    auto* main = *reinterpret_cast<void* const*>(kGameMain);
    if (!main)
        return EXEC_DEFAULT;
    using CurrentPlayer = int (__thiscall*)(void*);
    using GetHero = const unsigned char* (__thiscall*)(void*, int);
    const int player = reinterpret_cast<CurrentPlayer>(0x4CE6E0)(main);
    if (player < 0 || player > 7 || Read<signed char>(town + 1) != player)
        return EXEC_DEFAULT;

    const int heroId = garrison >= 0 ? garrison : visitor;
    const auto* hero = reinterpret_cast<GetHero>(0x4317D0)(main, heroId);
    if (!hero || Read<signed char>(hero + 0x22) != player)
        return EXEC_DEFAULT;

    using EquipPreset = int (__fastcall*)(unsigned, const unsigned char*, int);
    const auto equip = reinterpret_cast<EquipPreset>(moduleBase + hdBindLayout->equipPreset);
    if (equip(key - 2, hero, 1)) {
        using Refresh = void (__thiscall*)(void*);
        reinterpret_cast<Refresh>(0x5D5810)(manager);
    }
    return EXEC_DEFAULT;
}

DWORD WINAPI InstallTrace(void* self)
{
    if (!BuildLogPath(static_cast<HMODULE>(self)))
        return 0;
    StartUpdateCheck(static_cast<HMODULE>(self));

    HMODULE hd = nullptr;
    for (int attempt = 0; attempt < 100 && !hd; ++attempt) {
        hd = GetModuleHandleW(L"HD_HOTA.dll");
        if (!hd)
            Sleep(100);
    }
    if (!hd) {
        WriteStatus("HD_HOTA.dll not loaded");
        return 0;
    }

    hdBindLayout = FindHdBindLayout(reinterpret_cast<const unsigned char*>(hd));
    if (!hdBindLayout) {
        WriteStatus("HD_HOTA.dll build or hook bytes do not match");
        return 0;
    }
    moduleBase = reinterpret_cast<DWORD>(hd);

    Patcher* patcher = GetPatcher();
    PatcherInstance* instance = patcher ? patcher->CreateInstance("Attasik.ArtifactBindTrace") : nullptr;
    if (!instance ||
        !instance->WriteLoHook(moduleBase + hdBindLayout->afterTargetEquip, RestorePreset) ||
        !instance->WriteLoHook(moduleBase + hdBindLayout->afterUnequip, LogAfterUnequip)) {
        WriteStatus("failed to install diagnostic hook");
        return 0;
    }
    WriteStatus("diagnostic hook installed");
    const auto* townCode = reinterpret_cast<const unsigned char*>(kTownKeyHandler);
    if (GetModuleHandleW(nullptr) != reinterpret_cast<HMODULE>(0x400000) ||
        std::memcmp(townCode, kExpectedTownKey, sizeof kExpectedTownKey) != 0 ||
        !instance->WriteLoHook(kTownKeyHandler, HandleTownBind)) {
        WriteStatus("town key hook not installed: executable or code does not match");
    } else {
        WriteStatus("town key hook installed");
    }
    return 0;
}
}

#ifndef COMBO_TEST
BOOL APIENTRY DllMain(HMODULE self, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        HANDLE worker = CreateThread(nullptr, 0, InstallTrace, self, 0, nullptr);
        if (worker)
            CloseHandle(worker);
    }
    return TRUE;
}


#else
#include <cassert>

constexpr unsigned kHead = 1u << 0;
constexpr unsigned kCape = 1u << 1;
constexpr unsigned kNeck = 1u << 2;
constexpr unsigned kWeapon = 1u << 3;
constexpr unsigned kShield = 1u << 4;
constexpr unsigned kTorso = 1u << 5;
constexpr unsigned kRing = (1u << 6) | (1u << 7);
constexpr unsigned kFeet = 1u << 8;
constexpr unsigned kMisc = (15u << 9) | (1u << 18);

constexpr Recipe kFixtures[] = {
    {129, kWeapon, false, 6, {{31,kTorso},{32,kFeet},{33,kNeck},{34,kShield},{35,kWeapon},{36,kHead}}},
    {130, kCape, false, 3, {{54,kNeck},{55,kCape},{56,kFeet}}},
    {131, kMisc, false, 3, {{94,kRing},{95,kRing},{96,kMisc}}},
    {132, kTorso, false, 4, {{8,kWeapon},{14,kShield},{20,kHead},{26,kTorso}}},
    {133, kMisc, false, 5, {{118,kMisc},{119,kMisc},{120,kMisc},{121,kMisc},{122,kMisc}}},
    {134, kTorso, false, 9, {{37,kRing},{38,kWeapon},{39,kShield},{40,kTorso},{41,kFeet},
                            {42,kCape},{43,kNeck},{44,kHead},{45,kRing}}},
    {135, kWeapon, false, 4, {{12,kWeapon},{18,kShield},{24,kHead},{30,kTorso}}},
    {136, kHead, false, 2, {{71,kNeck},{123,kHead}}},
    {137, kMisc, false, 3, {{60,kMisc},{61,kMisc},{62,kMisc}}},
    {138, kMisc, false, 3, {{73,kMisc},{74,kMisc},{75,kMisc}}},
    {139, kRing, false, 3, {{76,kNeck},{77,kRing},{78,kCape}}},
    {140, kMisc, false, 4, {{109,kCape},{110,kRing},{111,kMisc},{113,kRing}}},
    {141, kCape, false, 3, {{66,kNeck},{67,kRing},{68,kCape}}},
    {142, kNeck, false, 3, {{57,kNeck},{58,kCape},{59,kFeet}}},
    {160, kMisc, false, 3, {{115,kMisc},{116,kMisc},{117,kMisc}}},
    {143, kWeapon, false, 4, {{10,kWeapon},{16,kShield},{22,kHead},{28,kTorso}}}
};

void Clear(Preset& preset)
{
    for (Artifact& artifact : preset)
        artifact = kEmpty;
}

Inventory EmptyInventory()
{
    Inventory inventory{};
    Clear(inventory.worn);
    for (Artifact& artifact : inventory.backpack)
        artifact = kEmpty;
    return inventory;
}

Catalog TestCatalog()
{
    constexpr unsigned count = 166;
    constexpr unsigned stride = 28;
    int artifacts[count][8]{};
    unsigned entries[kMaxRecipes][stride / 4]{};
    unsigned char banned[kMaxRecipes]{};
    constexpr unsigned masks[] = {
        0, kHead, kCape, kNeck, kWeapon, kShield, kTorso, kRing, kFeet, kMisc
    };

    for (auto& artifact : artifacts) {
        artifact[5] = -1;
        artifact[6] = -1;
    }
    for (unsigned index = 0; index < sizeof kFixtures / sizeof kFixtures[0]; ++index) {
        const Recipe& fixture = kFixtures[index];
        artifacts[fixture.id][5] = index;
        entries[index][0] = fixture.id;
        for (unsigned pos = 1; pos < sizeof masks / sizeof masks[0]; ++pos)
            if (masks[pos] == fixture.primarySlots)
                artifacts[fixture.id][2] = pos;
        for (unsigned i = 0; i < fixture.count; ++i) {
            const Component& part = fixture.parts[i];
            artifacts[part.id][6] = index;
            entries[index][1 + part.id / 32] |= 1u << (part.id % 32);
            for (unsigned pos = 1; pos < sizeof masks / sizeof masks[0]; ++pos)
                if (masks[pos] == part.slots)
                    artifacts[part.id][2] = pos;
        }
    }

    Catalog catalog{};
    assert(BuildCatalog({
        reinterpret_cast<const unsigned char*>(artifacts),
        reinterpret_cast<const unsigned char*>(entries),
        banned,
        reinterpret_cast<const unsigned char*>(masks),
        count, stride
    }, catalog));
    assert(catalog.count == sizeof kFixtures / sizeof kFixtures[0]);
    return catalog;
}

void TestRecipe(Catalog& catalog, Recipe& recipe)
{
    const Artifact combo{recipe.id, -1};
    Preset target;
    Clear(target);

    unsigned reserved = 0;
    const unsigned comboSlot = ReserveSlot(reserved, recipe.primarySlots);
    assert(comboSlot != kEquipmentSize);
    target[comboSlot] = combo;

    Inventory inventory = EmptyInventory();
    for (unsigned i = 0; i < recipe.count; ++i)
        assert(inventory.AddToBackpack({recipe.parts[i].id, -1}));

    const Inventory allLoose = inventory;
    Changes result = PlanBind(inventory, target, catalog);
    assert(result.assembled == 1 && result.disassembled == 0 && !result.partial);
    assert(inventory.Count(combo) == 1 && inventory.BackpackCount() == 1);
    assert(!PlanBind(inventory, target, catalog).assembled);

    Clear(target);
    reserved = 0;
    for (unsigned i = 0; i < recipe.count - 1; ++i) {
        const unsigned slot = ReserveSlot(reserved, recipe.parts[i].slots);
        assert(slot != kEquipmentSize);
        target[slot] = {recipe.parts[i].id, -1};
    }

    Inventory worn = EmptyInventory();
    worn.worn[comboSlot] = combo;
    recipe.banned = true;
    assert(!PlanBind(worn, target, catalog).disassembled);
    assert(worn.Count(combo) == 1);
    recipe.banned = false;

    for (Inventory* input : {&inventory, &worn}) {
        const auto split = PlanBind(*input, target, catalog);
        assert(!split.assembled && split.disassembled == 1 && !split.partial);
        assert(input->Count(combo) == 0);
        for (unsigned i = 0; i < recipe.count; ++i)
            assert(input->Count({recipe.parts[i].id, -1}) == 1);
    }

    inventory = allLoose;
    assert(inventory.AddToBackpack(combo));
    assert(!PlanBind(inventory, target, catalog).disassembled);
    assert(inventory.Count(combo) == 1);
    assert(inventory.Remove({recipe.parts[0].id, -1}));
    assert(PlanBind(inventory, target, catalog).disassembled == 1);
    assert(inventory.Count({recipe.parts[0].id, -1}) == 1);

    Inventory full = EmptyInventory();
    assert(full.AddToBackpack(combo));
    while (full.AddToBackpack({124, -1})) {}
    assert(!PlanBind(full, target, catalog).disassembled);
    assert(full.Count(combo) == 1 && full.BackpackCount() == kBackpackSlots);

    Clear(target);
    target[comboSlot] = combo;
    inventory = allLoose;
    assert(inventory.Remove({recipe.parts[recipe.count - 1].id, -1}));
    result = PlanBind(inventory, target, catalog);
    assert(!result.assembled && result.partial && !Requested(target, combo));
    for (unsigned i = 0; i < recipe.count - 1; ++i)
        assert(Requested(target, {recipe.parts[i].id, -1}) == 1);
    assert(inventory.BackpackCount() == recipe.count - 1);
}

int main()
{
    Catalog catalog = TestCatalog();
    for (unsigned i = 0; i < catalog.count; ++i)
        TestRecipe(catalog, catalog.recipes[i]);

    const Recipe& goose = *catalog.Find({160, -1});
    const Recipe& alliance = *catalog.Find({129, -1});
    Inventory inventory = EmptyInventory();
    assert(inventory.AddToBackpack({160, -1}));
    for (unsigned i = 0; i < alliance.count; ++i)
        assert(inventory.AddToBackpack({alliance.parts[i].id, -1}));

    Preset target;
    Clear(target);
    target[3] = {129, -1};
    target[10] = {115, -1};
    target[18] = {116, -1};
    Changes changes = PlanBind(inventory, target, catalog);
    assert(changes.assembled == 1 && changes.disassembled == 1 && !changes.partial);
    assert(inventory.Count({129, -1}) == 1 && inventory.Count({160, -1}) == 0);
    assert(inventory.Count({117, -1}) == 1);
    for (unsigned slot : kEquipmentSlots) {
        if (target[slot].id != -1)
            assert(inventory.Remove(target[slot]));
    }
    assert(inventory.BackpackCount() == 1 && inventory.Count({117, -1}) == 1);

    inventory = EmptyInventory();
    assert(inventory.AddToBackpack({160, -1}));
    assert(inventory.AddToBackpack({115, -1}));
    assert(inventory.AddToBackpack({116, -1}));
    Clear(target);
    target[9] = {160, -1};
    target[12] = {115, -1};
    target[18] = {116, -1};
    assert(!PlanBind(inventory, target, catalog).disassembled);
    assert(inventory.Count({160, -1}) == 1);

    inventory = EmptyInventory();
    assert(inventory.AddToBackpack({137, -1}));
    assert(inventory.AddToBackpack({115, -1}));
    assert(inventory.AddToBackpack({116, -1}));
    Clear(target);
    target[9] = {137, -1};
    target[18] = {160, -1};
    target[12] = {124, -1};
    assert(PlanBind(inventory, target, catalog).partial);
    assert(Equals(target[9], {137, -1}) && Equals(target[12], {124, -1}));
    assert(Requested(target, {115, -1}) + Requested(target, {116, -1}) == 1);

    Clear(target);
    inventory = EmptyInventory();
    assert(inventory.AddToBackpack({160, -1}));
    assert(inventory.AddToBackpack({160, -1}));
    target[9] = {115, -1};
    target[10] = {115, -1};
    assert(Disassemble(inventory, target, goose, 2) == 2);
    assert(inventory.Count({116, -1}) == 2 && inventory.Count({117, -1}) == 2);

    // Reproduce the actual bind and the six entries left by manual splitting.
    Clear(target);
    inventory = EmptyInventory();
    for (Artifact part : {Artifact{116,-1}, Artifact{115,-1}, Artifact{115,-1},
                          Artifact{117,-1}, Artifact{116,0}, Artifact{117,0}})
        assert(inventory.AddToBackpack(part));
    target[9] = {116, -1};
    target[10] = {160, -1};
    target[11] = {115, -1};
    changes = PlanBind(inventory, target, catalog);
    assert(changes.assembled == 1 && !changes.disassembled && !changes.partial);
    assert(changes.matchedSubtypes && Equals(target[9], {116, 0}));
    for (unsigned slot : {9u, 10u, 11u})
        assert(inventory.Remove(target[slot], Match::Exact));
    assert(inventory.BackpackCount() == 1 && inventory.Remove({117, 0}, Match::Exact));

    Clear(target);
    inventory = EmptyInventory();
    assert(inventory.AddToBackpack({160, 0}));
    assert(inventory.AddToBackpack({160, -1}));
    assert(inventory.AddToBackpack({1, 0}));
    target[9] = {116, 0};
    target[10] = {160, 0};
    target[11] = {115, -1};
    target[12] = {1, -1};
    changes = PlanBind(inventory, target, catalog);
    assert(changes.disassembled == 1 && changes.matchedSubtypes);
    for (unsigned slot : {9u, 10u, 11u})
        assert(inventory.Remove(target[slot], Match::Exact));
    assert(Equals(target[12], {1, -1}) && !inventory.Remove(target[12], Match::Exact));
    assert(inventory.Remove({1, 0}, Match::Exact));
    assert(inventory.BackpackCount() == 1 && inventory.Remove({117, -1}, Match::Exact));

    std::printf("Verified %u recipes: assembly, worn and backpack split, partial, bans and capacity.\n",
                catalog.count);
    std::puts("Verified both two-Goose binds and exact subtype matching without changing spell scrolls.");
}
#endif
