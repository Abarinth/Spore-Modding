#pragma once

#include <Spore/BasicIncludes.h>
#include <Spore/App/IMessageManager.h>
#include <Spore/App/Property.h>
#include <Spore/Editors/Editor.h>
#include <Spore/Resource/DatabasePackedFile.h>
#include <Spore/Resource/Paths.h>

#include "ShareBadge.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <vector>

namespace
{
    using CreatureShareSafety::Finding;
    // Resource types, groups and palette properties etc
    constexpr uint32_t propType = 0x00B1B104;
    constexpr uint32_t editorConfigGroup = 0x40600100;
    constexpr uint32_t paintScriptGroup = 0x406A0200;
    constexpr uint32_t cellPartsGroup = 0x40616000;
    constexpr uint32_t creaturePartsGroup = 0x40626000;
    constexpr uint32_t buildingPartsGroup = 0x40636000;
    constexpr uint32_t vehiclePartsGroup = 0x40646000;
    constexpr uint32_t cellPartItemsGroup = 0x406B6D01;
    constexpr uint32_t cellPartPage = 0xA200029A;
    constexpr uint32_t earlyCreaturePartItemsGroup = 0x406B6D0A;
    constexpr uint32_t earlyCreatureCellPartPage = 0x3AD89643;
    constexpr uint32_t cellPaintItemsGroup = 0x406B6D06;
    constexpr uint32_t completeCellPaintItemsGroup = 0x406B6D07;
    constexpr uint32_t creaturePaintItemsGroup = 0x406B6D0D;
    constexpr uint32_t buildingPaintItemsGroup = 0x406B6D29;
    constexpr uint32_t vehiclePaintItemsGroup = 0x406B6D3C;
    constexpr uint32_t palettePagePartItems = 0xEEEAD734;
    constexpr uint32_t paintThemePaints = 0xB0E066A7;
    constexpr uint32_t editorDefaultSkinPaintScripts = 0x05E68C2E;
    constexpr uint32_t editorDefaultPaintTheme = 0xB1ABF848;

    struct EditorProfile
    {
        uint32_t modelType;
        uint32_t configID;
        uint32_t paintItemsGroup;
    };

    // Different editors
    constexpr EditorProfile editorProfiles[] = {
        {kCreature, id("CreatureEditorSetup"), creaturePaintItemsGroup},
        {kTribeCreature, id("TribalAccessoriesEditorSetup"), creaturePaintItemsGroup},
        {kCivCreature, id("CivAccessoriesEditorSetup"), creaturePaintItemsGroup},
        {kSpaceCreature, id("SpaceAccessoriesEditorSetup"), creaturePaintItemsGroup},
        {kAdventurerCreature, id("AdventurerAccessoriesEditorSetup"), creaturePaintItemsGroup},
        {kBuildingCityHall, id("BuildingCityHall"), buildingPaintItemsGroup},
        {kBuildingEntertainment, id("BuildingEntertainment"), buildingPaintItemsGroup},
        {kBuildingIndustry, id("BuildingFactory"), buildingPaintItemsGroup},
        {kBuildingHouse, id("BuildingHouse"), buildingPaintItemsGroup},
        {kVehicleHarvester, id("VehicleHarvester"), vehiclePaintItemsGroup},
        {kVehicleMilitaryLand, id("VehicleMilitaryLand"), vehiclePaintItemsGroup},
        {kVehicleMilitaryWater, id("VehicleMilitaryWater"), vehiclePaintItemsGroup},
        {kVehicleMilitaryAir, id("VehicleMilitaryAir"), vehiclePaintItemsGroup},
        {kVehicleCulturalLand, id("VehicleCulturalLand"), vehiclePaintItemsGroup},
        {kVehicleCulturalWater, id("VehicleCulturalWater"), vehiclePaintItemsGroup},
        {kVehicleCulturalAir, id("VehicleCulturalAir"), vehiclePaintItemsGroup},
        {kVehicleEconomicLand, id("VehicleEconomicLand"), vehiclePaintItemsGroup},
        {kVehicleEconomicWater, id("VehicleEconomicWater"), vehiclePaintItemsGroup},
        {kVehicleEconomicAir, id("VehicleEconomicAir"), vehiclePaintItemsGroup},
        {kVehicleColonyLand, id("VehicleColonyLand"), vehiclePaintItemsGroup},
        {kVehicleColonyWater, id("VehicleColonyWater"), vehiclePaintItemsGroup},
        {kVehicleColonyAir, id("VehicleColonyAir"), vehiclePaintItemsGroup},
        {kVehicleUFO, id("UFOEditorSetup"), vehiclePaintItemsGroup},
    };

    // The native validator allows an extra one over 65536 at each scale bound
    // Mods may change the tolerance...?
    constexpr float scaleTolerance = 1.0f / 65536.0f;

    constexpr std::array<uint32_t, 6> textureProperties = {
        0x02424655, 0x02424656, 0x02424657, // Skinpaint diffuse, spec/bump, tint mask
        0x02F235D0, 0x02F3B25A, 0x02F3B8EC  // Model diffuse, emissive, normal/spec
    };

    struct PartRules
    {
        Finding finding = Finding::Unknown;
        float minScale = 0.2f;
        float maxScale = 3.0f;
        int score = 0;
        int bones = 0;
        int32_t bakeLevel = 0;
        bool nullBlock = false;
        bool vertebra = false;
        bool mouth = false;
        std::array<ResourceKey, textureProperties.size()> textures{};
    };

    // A negative limit means the official editor did not supply a usable value
    struct Limits
    {
        int32_t score = -1;
        int32_t bones = -1;
        int32_t bakedParts = -1;
        int32_t totalParts = -1;
        float geometry = -1.0f;
        bool symmetry = false;
        std::set<uint32_t> defaultPaints;
        bool defaultPaintsComplete = false;
    };

    struct PaintCatalog
    {
        std::set<uint32_t> paints;
        bool complete = false;
    };

    class OfficialPropertyList final : public App::PropertyList
    {
    public:
        const OfficialPropertyList* Parent() const
        {
            return static_cast<const OfficialPropertyList*>(mpParent.get());
        }

        // From investigation (take with a grain of salt, may not be fully right)
        // Universal Property Enhancer detours the base lookup and replaces values
        // in place, even for lists read directly from an official package
        bool GetProperty(uint32_t propertyID, App::Property*& result) const override
        {
            const auto entry = mProperties.find(propertyID);
            if (entry != mProperties.end())
            {
                result = const_cast<App::Property*>(&entry->second);
                return true;
            }
            return mpParent && mpParent->GetProperty(propertyID, result);
        }
    };

    std::vector<DatabasePackedFilePtr> officialPackages;
    std::map<ResourceKey, PartRules> partRules;
    std::map<ResourceKey, Limits> editorLimits;
    std::map<ResourceKey, bool> officialKeys;
    std::map<uint32_t, PaintCatalog> officialPaintsByGroup;
    bool baselineReady = false;
    bool baselineAttempted = false;

    // The live resource manager could hand a mod's replacement for a stock part
    // Read the original packages so the safety check sees vanilla values
    enum class PackageStatus { Opened, Missing, Unreadable };

    PackageStatus OpenOfficialPackage(const std::filesystem::path& directory, const char* name)
    {
        const auto path = directory / name;
        std::error_code error;
        const bool exists = std::filesystem::exists(path, error);
        if (!error && !exists)
            return PackageStatus::Missing;
        if (!error)
        {
            const auto location = path.u16string();
            DatabasePackedFilePtr package = new Resource::DatabasePackedFile(location.c_str());
            if (package->Initialize() && package->Open(IO::AccessFlags::Read) && package->mpIndex)
            {
                officialPackages.push_back(package);
                return PackageStatus::Opened;
            }
        }
        ModAPI::Log("CreatureShareSafety: could not read official package %s", name);
        return PackageStatus::Unreadable;
    }

    void OpenOfficialPackages()
    {
        // TODO : needs testing with the live disc version of Spore, this is all based on
        // the exe and research online

        baselineAttempted = true;
        const auto* appDirectory = Resource::Paths::GetAppDir();
        const auto* dataDirectory = Resource::Paths::GetDataDir();
        if (!appDirectory || !*appDirectory || !dataDirectory || !*dataDirectory)
        {
            ModAPI::Log("CreatureShareSafety: official package baseline unavailable (ModAPI game directories unavailable)");
            return;
        }
        const auto expansionRoot = (std::filesystem::path(appDirectory) / "..").lexically_normal();
        auto expansionData = expansionRoot / "DataEP1";

        // Modern GA data dir is slightly different from disc
        std::error_code error;
        if (!std::filesystem::exists(expansionData / "Spore_EP1_Data.package", error) && !error)
            expansionData = expansionRoot / "Data";
        const std::filesystem::path coreData(dataDirectory);
        const auto coreRoot = (coreData / "..").lexically_normal();

        // Match expansion and patch precedence
        bool complete = true;
        const auto openRequired = [&](const std::filesystem::path& directory, const char* name) {
            const auto status = OpenOfficialPackage(directory, name);
            if (status == PackageStatus::Missing)
                ModAPI::Log("CreatureShareSafety: missing official package %s", name);
            complete &= status == PackageStatus::Opened;
        };

        complete &= OpenOfficialPackage(expansionData, "EP1_PatchData.package") != PackageStatus::Unreadable;
        openRequired(expansionData, "Spore_EP1_Data.package");
        openRequired(expansionData, "Spore_EP1_Content_02.package");
        openRequired(expansionData, "Spore_EP1_Content_01.package");
        openRequired(coreData, "PatchData.package");

        // Disc C&C seems to install beside SPORE and SPORE_EP1
        auto booster = PackageStatus::Missing;
        for (const auto& directory : {expansionRoot / "bp1content", coreRoot / "bp1content",
            expansionRoot / "BP1Data", coreRoot / "BP1Data", (expansionRoot / ".." / "SPORE_BP1").lexically_normal(),
            (coreRoot / ".." / "SPORE_BP1").lexically_normal()})
        {
            booster = OpenOfficialPackage(directory, "BoosterPack_01.package");
            if (booster != PackageStatus::Missing)
                break;
        }
        complete &= booster != PackageStatus::Unreadable;
        openRequired(coreData, "Spore_Pack_03.package");
        openRequired(coreData, "Spore_Content.package");
        openRequired(coreData, "Spore_Graphics.package");
        openRequired(coreData, "Spore_Game.package");

        // The Dr Pepper Bot Parts Pack is distributed separately from the other DLC
        // Not sure on how disc version may differ, this covers my own setup
        auto botParts = OpenOfficialPackage(expansionData, "BP2_Data.package");
        if (botParts == PackageStatus::Missing)
            botParts = OpenOfficialPackage(coreData, "BP2_Data.package");

        // An unreadable package earlier in the search order could hide stock overrides
        baselineReady = complete && botParts != PackageStatus::Unreadable;
        ModAPI::Log("CreatureShareSafety: official package baseline %s (%u packages opened)",
            baselineReady ? "ready" : "unavailable", static_cast<unsigned>(officialPackages.size()));
    }

    Resource::DatabasePackedFile* OfficialPackage(const ResourceKey& key)
    {
        for (const auto& package : officialPackages)
        {
            if (package->mpIndex && package->mpIndex->GetFileInfo(key))
                return package.get();
        }
        return nullptr;
    }

    bool IsOfficial(const ResourceKey& key)
    {
        const auto cached = officialKeys.find(key);
        if (cached != officialKeys.end())
            return cached->second;
        return officialKeys.emplace(key, OfficialPackage(key) != nullptr).first->second;
    }

    eastl::intrusive_ptr<OfficialPropertyList> ReadOfficialProperties(const ResourceKey& key, int depth = 0)
    {
        auto* package = OfficialPackage(key);
        // Bound the inheritance walk in case property lists refer back to one another
        if (!package || depth >= 16)
            return nullptr;
        Resource::IRecord* record = nullptr;
        if (!package->OpenRecord(key, &record) || !record)
            return nullptr;

        eastl::intrusive_ptr<OfficialPropertyList> properties = new OfficialPropertyList();
        auto* stream = record->GetStream();
        const bool read = stream && properties->Read(stream);
        package->CloseRecord(record);
        if (!read)
            return nullptr;

        ResourceKey parentKey;
        if (App::Property::GetKey(properties.get(), 0x00B2CCCB, parentKey) && parentKey.instanceID) // Spore property ID for the parent property resource used for inheritance
        {
            // An omitted parent group means the parent is in the same resource group
            if (!parentKey.groupID)
                parentKey.groupID = key.groupID;
            parentKey.typeID = propType;
            auto parent = ReadOfficialProperties(parentKey, depth + 1);
            
            if (!parent)
                return nullptr;
            properties->SetParent(parent.get());
        }
        properties->SetResourceKey(key);
        return properties;
    }

    void CollectOfficialPropertyKeys(uint32_t group, std::set<ResourceKey>& result)
    {
        Resource::StandardFileFilter filter(ResourceKey::kWildcardID, group, propType);
        for (const auto& package : officialPackages)
        {
            eastl::vector<ResourceKey> keys;
            package->GetKeyList(keys, &filter);
            result.insert(keys.begin(), keys.end());
        }
    }

    struct CellPartCatalog
    {
        std::set<ResourceKey> cellParts;
        std::set<ResourceKey> convertedParts;
        std::set<ResourceKey> convertedPartTemplates;
    };

    // Cell parts acting up as some hidden parts seem to derive from other parts, like hidden Spike
    // Needs to be treated otherwise it could be mistakenly considered hidden or disallowed
    void AddCellPalette(const ResourceKey& pageKey, uint32_t partGroup, CellPartCatalog& catalog)
    {
        const auto page = ReadOfficialProperties(pageKey);
        eastl::vector<ResourceKey> items;
        if (!page || !App::Property::GetArrayKey(page.get(), palettePagePartItems, items))
            return;
        auto& allowedParts = partGroup == cellPartsGroup ? catalog.cellParts : catalog.convertedParts;
        for (const auto& item : items)
        {
            if (!item.instanceID || item.groupID != partGroup)
                continue;
            const ResourceKey key{item.instanceID, propType, partGroup};
            allowedParts.insert(key);
            const auto props = ReadOfficialProperties(key);
            auto* parent = props ? props->Parent() : nullptr;

            // Go through parent and add all relevant parents to the allowed parts
            for (; parent && parent->GetResourceKey().groupID == partGroup; parent = parent->Parent())
                allowedParts.insert(parent->GetResourceKey());
            if (partGroup == creaturePartsGroup && parent)
                catalog.convertedPartTemplates.insert(parent->GetResourceKey());
        }
    }

    const CellPartCatalog& OfficialCellParts()
    {
        static const auto catalog = []
        {
            CellPartCatalog result;
            AddCellPalette({cellPartPage, propType, cellPartItemsGroup}, cellPartsGroup, result);

            // The early creature editor has a separate page for the stock cell conversions
            AddCellPalette({earlyCreatureCellPartPage, propType, earlyCreaturePartItemsGroup},
                creaturePartsGroup, result);
            return result;
        }();
        return catalog;
    }

    bool IsHiddenCellPart(const ResourceKey& key, const OfficialPropertyList& props, const CellPartCatalog& catalog)
    {
        if (key.groupID == cellPartsGroup)
            return catalog.cellParts.find(key) == catalog.cellParts.end();
        if (catalog.convertedParts.find(key) != catalog.convertedParts.end())
            return false;

        // Match the stock conversion template because a hidden variant can have a
        // different mesh from its Cell counterpart or share a mesh with an allowed part
        for (auto* parent = props.Parent(); parent; parent = parent->Parent())
            if (catalog.convertedPartTemplates.find(parent->GetResourceKey()) != catalog.convertedPartTemplates.end())
                return true;
        return false;
    }

    const PartRules& RulesFor(const ResourceKey& key)
    {
        const auto [entry, inserted] = partRules.try_emplace(key);
        auto& rules = entry->second;
        if (!inserted)
            return rules;
        if (!IsOfficial(key))
        {
            rules.finding = Finding::CustomPart;
            return rules;
        }

        auto props = ReadOfficialProperties(key);
        if (!props)
            // If the properties could not be read, return default rules
            return rules;

        App::Property::GetFloat(props.get(), 0xF023ED73, rules.minScale); // Minimum allowed scale for a part
        App::Property::GetFloat(props.get(), 0xF023ED79, rules.maxScale); // Maximum allowed scale for a part
        App::Property::GetInt32(props.get(), 0x3C652302, rules.score); // Complexity score per copy of a part
        App::Property::GetInt32(props.get(), 0x51FA9DFA, rules.bones); // Bone count per copy of a part
        App::Property::GetInt32(props.get(), 0x04460B63, rules.bakeLevel); // Property modelBakeLevel
        App::Property::GetBool(props.get(), 0x02437197, rules.nullBlock); // Property modelIsNullBlock
        App::Property::GetBool(props.get(), 0xAFFF3A14, rules.vertebra); // Property modelIsVertebra

        if (!rules.vertebra && !rules.nullBlock &&
            (key.groupID == cellPartsGroup || key.groupID == creaturePartsGroup))
        {
            const auto& catalog = OfficialCellParts();
            if (key.groupID == cellPartsGroup && catalog.cellParts.empty())
                return rules;
            if (IsHiddenCellPart(key, *props, catalog))
            {
                rules.finding = Finding::HiddenCellPart;
                return rules;
            }
        }

        int32_t mouth = 0;
        int32_t cellMouth = 0;
        App::Property::GetInt32(props.get(), 0xB00F0FEC, mouth); // Property modelCapabilityMouth
        App::Property::GetInt32(props.get(), 0x11B79301, cellMouth); // Property modelCapabilityCellMouth
        rules.mouth = mouth > 0 || cellMouth > 0;
        for (size_t i = 0; i < textureProperties.size(); ++i)
            App::Property::GetKey(props.get(), textureProperties[i], rules.textures[i]);
        rules.finding = Finding::Clear;
        return rules;
    }

    bool AddOfficialPaintTheme(uint32_t theme, std::set<uint32_t>& paints)
    {
        auto properties = ReadOfficialProperties({theme, propType, paintScriptGroup});
        if (!properties)
            return false;
        paints.insert(theme);
        eastl::vector<ResourceKey> effects;
        if (App::Property::GetArrayKey(properties.get(), paintThemePaints, effects))
            for (const auto& effect : effects)
                paints.insert(effect.instanceID);
        return true;
    }

    const Limits& LimitsFor(const Editors::cEditor& editor, const EditorProfile& profile)
    {
        // Trust a live editor key only if it resolves to an official editor configuration
        const ResourceKey fallback{profile.configID, propType, editorConfigGroup};
        auto key = editor.mpPropList ? editor.mpPropList->GetResourceKey() : fallback;
        if (key.groupID != editorConfigGroup || !IsOfficial(key))
            key = fallback;

        const auto [entry, inserted] = editorLimits.try_emplace(key);
        auto& limits = entry->second;
        if (inserted)
        {
            if (auto props = ReadOfficialProperties(key))
            {
                limits.defaultPaintsComplete = true;
                App::Property::GetInt32(props.get(), id("editorComplexityLimit"), limits.score);
                App::Property::GetInt32(props.get(), 0x047C1D1B, limits.bones); // Property editorBoneComplexityLimit
                App::Property::GetInt32(props.get(), 0x04DBC51F, limits.bakedParts); // Property editorMaxBakedBlocks
                App::Property::GetInt32(props.get(), 0x0684A675, limits.totalParts); // Property editorMaxBlockCount
                App::Property::GetFloat(props.get(), 0x066F72AE, limits.geometry); // Property editorMaxGeomScore
                App::Property::GetBool(props.get(), 0x300DD020, limits.symmetry); // Property editorUseSymmetry
                eastl::vector<uint32_t> defaultPaints;
                if (App::Property::GetArrayUInt32(props.get(), editorDefaultSkinPaintScripts, defaultPaints))
                    limits.defaultPaints.insert(defaultPaints.begin(), defaultPaints.end());
                ResourceKey defaultTheme;
                if (App::Property::GetKey(props.get(), editorDefaultPaintTheme, defaultTheme) && defaultTheme.instanceID)
                    limits.defaultPaintsComplete = AddOfficialPaintTheme(defaultTheme.instanceID, limits.defaultPaints);
            }
        }
        return limits;
    }

    const PaintCatalog& OfficialPaintsFor(uint32_t group)
    {
        const auto [entry, inserted] = officialPaintsByGroup.try_emplace(group);
        auto& catalog = entry->second;
        if (!inserted)
            return catalog;

        std::set<ResourceKey> pages;
        CollectOfficialPropertyKeys(group, pages);
        catalog.complete = !pages.empty();
        if (group == creaturePaintItemsGroup)
        {
            // A creature can carry its official cell Stage paint into the creature stage and beyond
            // Needs to be taken into account or false positives may occur when opening them
            CollectOfficialPropertyKeys(cellPaintItemsGroup, pages);
            CollectOfficialPropertyKeys(completeCellPaintItemsGroup, pages);
        }

        // The shared script and effect groups also contain paints for other editors
        // Read the selected editor family's palette, including official DLC pages
        std::set<uint32_t> themes;
        for (const auto& page : pages)
        {
            auto properties = ReadOfficialProperties(page);
            eastl::vector<ResourceKey> items;
            if (!properties || !App::Property::GetArrayKey(properties.get(), palettePagePartItems, items))
            {
                catalog.complete = false;
                continue;
            }
            for (const auto& item : items)
                if (item.instanceID && (!item.groupID || item.groupID == paintScriptGroup))
                    themes.insert(item.instanceID);
        }
        for (const auto theme : themes)
            catalog.complete &= AddOfficialPaintTheme(theme, catalog.paints);

        // Some stock houses and entertainment buildings use this older paint,
        // which is saved in their models but omitted from the current palette
        // Maybe accessible somehow? Look into it more later
        if (group == buildingPaintItemsGroup)
            catalog.complete &= AddOfficialPaintTheme(id("be_simple_01"), catalog.paints);
        return catalog;
    }

    Finding CheckPaint(uint32_t instanceID, const EditorProfile& profile, const Limits& limits)
    {
        if (!instanceID || limits.defaultPaints.find(instanceID) != limits.defaultPaints.end())
            return Finding::Clear;
        const auto& catalog = OfficialPaintsFor(profile.paintItemsGroup);
        if (catalog.paints.find(instanceID) != catalog.paints.end())
            return Finding::Clear;
        return catalog.complete && limits.defaultPaintsComplete ? Finding::CustomPaint : Finding::Unknown;
    }

    bool HasCustomTexture(const App::PropertyList* props, const PartRules& rules)
    {
        for (size_t i = 0; i < textureProperties.size(); ++i)
        {
            ResourceKey texture;
            // Some stock tint masks use an RDX reference to a texture packed as RW4
            if (App::Property::GetKey(props, textureProperties[i], texture) && texture.instanceID &&
                texture.typeID && texture.groupID && texture != rules.textures[i] && !IsOfficial(texture))
                return true;
        }
        return false;
    }
}
