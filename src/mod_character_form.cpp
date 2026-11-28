#include "ScriptMgr.h"
#include "Player.h"
#include "Chat.h"
#include "SpellAuras.h"
#include "SpellInfo.h"
#include "Config.h"
#include "DatabaseEnv.h"
#include "EventProcessor.h"
#include <unordered_map>
#include <vector>
#include <string>
#include <sstream>
#include <cstdlib>

struct CharacterFormOption
{
    uint32 displayId;
    std::string name;
};

struct CharacterFormData
{
    bool enabled = false;
    uint32 displayId = 0;
};

// Configuración global cargada desde mod_character_form.conf
static bool sModuleEnabled = true;
static bool sIgnoreFaction = false;
static std::vector<CharacterFormOption> sBothOptions;
static std::vector<CharacterFormOption> sAllianceOptions;
static std::vector<CharacterFormOption> sHordeOptions;

// Caché en memoria por GUID del personaje: guid -> {enabled, displayId}
static std::unordered_map<uint32, CharacterFormData> sActiveCharacterForms;

// Transformaciones metamórficas de Druida (delegadas a mod-druid-forms)
static bool IsDruidFormSpell(uint32 spellId)
{
    switch (spellId)
    {
        case 768:   // Cat Form
        case 5487:  // Bear Form
        case 9634:  // Dire Bear Form
        case 783:   // Travel Form
        case 1066:  // Aquatic Form
        case 33891: // Tree of Life
        case 24858: // Moonkin Form
        case 33943: // Flight Form
        case 40120: // Swift Flight Form
            return true;
        default:
            return false;
    }
}

// Auras de otras clases con cambio de forma que deben reaplicar el displayId al terminar
static bool IsOtherShapeshiftEndSpell(uint32 spellId, bool& isWarlockMeta)
{
    isWarlockMeta = false;
    switch (spellId)
    {
        case 2645:  // Shaman Ghost Wolf
            return true;
        case 47241: // Warlock Metamorphosis
            isWarlockMeta = true;
            return true;
        default:
            return false;
    }
}

// Verifica si el jugador tiene activa Ghost Wolf o Metamorphosis para ceder el control mientras duren
static bool HasActiveShamanOrWarlockForm(Player* player)
{
    if (!player)
        return false;

    return player->HasAura(2645) || player->HasAura(47241);
}

static bool IsPlayerInDruidForm(Player* player)
{
    if (!player)
        return false;

    uint8 form = player->GetShapeshiftForm();
    return form == FORM_CAT || form == FORM_BEAR || form == FORM_DIREBEAR ||
           form == FORM_MOONKIN || form == FORM_TREE || form == FORM_TRAVEL ||
           form == FORM_AQUA || form == FORM_FLIGHT || form == FORM_FLIGHT_EPIC;
}

static std::string TrimString(std::string const& s)
{
    size_t start = s.find_first_not_of(" \t\r\n");
    if (start == std::string::npos)
        return "";
    size_t end = s.find_last_not_of(" \t\r\n");
    return s.substr(start, end - start + 1);
}

static void ParseFormConfigList(std::string const& raw, std::vector<CharacterFormOption>& outList)
{
    outList.clear();
    std::stringstream ss(raw);
    std::string token;

    while (std::getline(ss, token, ','))
    {
        token = TrimString(token);
        if (token.empty())
            continue;

        size_t colon = token.find(':');
        if (colon == std::string::npos)
            continue;

        std::string idStr = TrimString(token.substr(0, colon));
        std::string nameStr = TrimString(token.substr(colon + 1));

        // Soporta nombres opcionalmente envueltos en comillas dobles: ID:"Etiqueta"
        if (nameStr.size() >= 2 && nameStr.front() == '"' && nameStr.back() == '"')
        {
            nameStr = nameStr.substr(1, nameStr.size() - 2);
        }

        if (idStr.empty() || nameStr.empty())
            continue;

        char* endPtr = nullptr;
        unsigned long parsedId = std::strtoul(idStr.c_str(), &endPtr, 10);
        if (endPtr == idStr.c_str())
            continue;

        outList.push_back({ static_cast<uint32>(parsedId), nameStr });
    }
}

static std::vector<CharacterFormOption> GetAvailableOptionsForPlayer(Player* player)
{
    std::vector<CharacterFormOption> options = sBothOptions;
    if (!player)
        return options;

    if (sIgnoreFaction)
    {
        options.insert(options.end(), sAllianceOptions.begin(), sAllianceOptions.end());
        options.insert(options.end(), sHordeOptions.begin(), sHordeOptions.end());
    }
    else if (player->GetTeamId() == TEAM_ALLIANCE)
    {
        options.insert(options.end(), sAllianceOptions.begin(), sAllianceOptions.end());
    }
    else
    {
        options.insert(options.end(), sHordeOptions.begin(), sHordeOptions.end());
    }

    return options;
}

static void SavePlayerFormToDB(uint32 guid, CharacterFormData const& data)
{
    CharacterDatabase.Execute(
        "INSERT INTO character_form_selections (guid, enabled, display_id) VALUES ({}, {}, {}) "
        "ON DUPLICATE KEY UPDATE enabled = {}, display_id = {}",
        guid, data.enabled ? 1 : 0, data.displayId, data.enabled ? 1 : 0, data.displayId
    );
}

static void SyncCharacterScaleFromDB(Player* player)
{
    if (!player || !player->IsInWorld() || IsPlayerInDruidForm(player) || HasActiveShamanOrWarlockForm(player))
        return;

    uint32 guid = player->GetGUID().GetCounter();
    QueryResult result = CharacterDatabase.Query(
        "SELECT scale FROM character_scale WHERE guid = {}",
        guid
    );

    if (result)
    {
        Field* fields = result->Fetch();
        float scale = fields[0].Get<float>();
        player->SetObjectScale(scale == 1.0f ? 1.01f : 1.0f);
        player->SetObjectScale(scale);
    }
}

static void ApplyCharacterFormNow(Player* player, bool syncScale = false)
{
    if (!sModuleEnabled || !player || !player->IsInWorld())
        return;

    // Cede el control si está en forma de Druida (mod-druid-forms)
    if (IsPlayerInDruidForm(player))
        return;

    // Cede el control mientras tenga Ghost Wolf o Metamorphosis activos
    if (HasActiveShamanOrWarlockForm(player))
        return;

    uint32 guid = player->GetGUID().GetCounter();
    auto it = sActiveCharacterForms.find(guid);
    if (it == sActiveCharacterForms.end())
        return;

    CharacterFormData const& data = it->second;
    if (!data.enabled)
        return;

    // Solo modifica el displayId; nunca toca SetObjectScale salvo syncScale explícito tras shapeshift
    uint32 targetDisplayId = (data.displayId == 0) ? player->GetNativeDisplayId() : data.displayId;
    if (player->GetDisplayId() != targetDisplayId)
    {
        player->SetDisplayId(targetDisplayId);
    }

    if (syncScale)
    {
        SyncCharacterScaleFromDB(player);
    }
}

class CharacterFormApplyEvent : public BasicEvent
{
public:
    explicit CharacterFormApplyEvent(Player* player, bool syncScale = false)
        : _player(player), _syncScale(syncScale) {}

    bool Execute(uint64 /*et*/, uint32 /*pTime*/) override
    {
        if (_player && _player->IsInWorld())
        {
            ApplyCharacterFormNow(_player, _syncScale);
        }
        return true;
    }

private:
    Player* _player;
    bool _syncScale;
};

static void ScheduleCharacterFormApply(Player* player, uint32 delayMs = 400, bool syncScale = false)
{
    if (!sModuleEnabled || !player)
        return;

    player->m_Events.AddEvent(
        new CharacterFormApplyEvent(player, syncScale),
        player->m_Events.CalculateTime(delayMs)
    );
}

class CharacterFormWorldScript : public WorldScript
{
public:
    CharacterFormWorldScript() : WorldScript("CharacterFormWorldScript") {}

    void OnAfterConfigLoad(bool /*reload*/) override
    {
        sModuleEnabled = sConfigMgr->GetOption<bool>("CharacterForm.Enable", true);
        sIgnoreFaction = sConfigMgr->GetOption<bool>("CharacterForm.IgnoreFaction", false);

        ParseFormConfigList(sConfigMgr->GetOption<std::string>("CharacterForm.Both", ""), sBothOptions);
        ParseFormConfigList(sConfigMgr->GetOption<std::string>("CharacterForm.Alliance", ""), sAllianceOptions);
        ParseFormConfigList(sConfigMgr->GetOption<std::string>("CharacterForm.Horde", ""), sHordeOptions);
    }
};

class CharacterFormPlayerScript : public PlayerScript
{
public:
    CharacterFormPlayerScript() : PlayerScript("CharacterFormPlayerScript") {}

    void OnPlayerLogin(Player* player) override
    {
        if (!sModuleEnabled || !player)
            return;

        uint32 guid = player->GetGUID().GetCounter();
        QueryResult result = CharacterDatabase.Query(
            "SELECT enabled, display_id FROM character_form_selections WHERE guid = {}",
            guid
        );

        if (result)
        {
            Field* fields = result->Fetch();
            bool enabled = fields[0].Get<uint8>() != 0;
            uint32 displayId = fields[1].Get<uint32>();
            sActiveCharacterForms[guid] = { enabled, displayId };
        }

        ApplyCharacterFormNow(player, false);
    }

    void OnPlayerLogout(Player* player) override
    {
        if (!player)
            return;

        sActiveCharacterForms.erase(player->GetGUID().GetCounter());
    }

    void OnPlayerMapChanged(Player* player) override
    {
        ScheduleCharacterFormApply(player, 400, false);
    }

    void OnPlayerUpdateZone(Player* player, uint32 /*newZone*/, uint32 /*newArea*/) override
    {
        ScheduleCharacterFormApply(player, 400, false);
    }
};

class CharacterFormUnitScript : public UnitScript
{
public:
    CharacterFormUnitScript() : UnitScript("CharacterFormUnitScript") {}

    void OnAuraRemove(Unit* unit, AuraApplication* aurApp, AuraRemoveMode /*mode*/) override
    {
        if (!sModuleEnabled || !unit || !aurApp)
            return;

        Player* player = unit->ToPlayer();
        if (!player)
            return;

        SpellInfo const* spellInfo = aurApp->GetBase()->GetSpellInfo();
        if (!spellInfo)
            return;

        if (IsDruidFormSpell(spellInfo->Id))
        {
            ScheduleCharacterFormApply(player, 400, true);
            return;
        }

        bool isWarlockMeta = false;
        if (IsOtherShapeshiftEndSpell(spellInfo->Id, isWarlockMeta))
        {
            ScheduleCharacterFormApply(player, 400, true);
            if (isWarlockMeta)
            {
                ScheduleCharacterFormApply(player, 900, true);
            }
        }
    }
};

using namespace Acore::ChatCommands;

class CharacterFormCommandScript : public CommandScript
{
public:
    CharacterFormCommandScript() : CommandScript("CharacterFormCommandScript") {}

    ChatCommandTable GetCommands() const override
    {
        static ChatCommandTable commandTable =
        {
            { "character_form", HandleCharacterFormCommand, SEC_PLAYER, Console::No }
        };
        return commandTable;
    }

    static bool HandleCharacterFormCommand(ChatHandler* handler, char const* args)
    {
        if (!sModuleEnabled)
        {
            handler->SendSysMessage("El modulo CharacterForm esta deshabilitado en la configuracion.");
            return true;
        }

        Player* player = handler->GetSession()->GetPlayer();
        if (!player)
            return false;

        uint32 guid = player->GetGUID().GetCounter();
        CharacterFormData& data = sActiveCharacterForms[guid];

        std::string argStr = args ? TrimString(args) : "";

        // Sin argumentos: muestra estado actual y menú numerado de opciones
        if (argStr.empty())
        {
            handler->PSendSysMessage("Estado actual: {} | DisplayID actual: {}",
                data.enabled ? "ACTIVO" : "DESACTIVADO", data.displayId);

            std::vector<CharacterFormOption> options = GetAvailableOptionsForPlayer(player);
            if (options.empty())
            {
                handler->SendSysMessage("No hay opciones configuradas en mod_character_form.conf.");
            }
            else
            {
                handler->SendSysMessage("Opciones disponibles:");
                for (size_t i = 0; i < options.size(); ++i)
                {
                    handler->PSendSysMessage("[{}] - {} (ID: {})", i + 1, options[i].name, options[i].displayId);
                }
            }

            handler->SendSysMessage("Uso: .character_form on | off | <numero> | id <displayId>");
            return true;
        }

        // Activar
        if (argStr == "on" || argStr == "1")
        {
            data.enabled = true;
            SavePlayerFormToDB(guid, data);
            ApplyCharacterFormNow(player, false);
            handler->SendSysMessage("Forma de personaje ACTIVADA.");
            return true;
        }

        // Desactivar y restaurar modelo nativo
        if (argStr == "off" || argStr == "0")
        {
            data.enabled = false;
            SavePlayerFormToDB(guid, data);

            if (!IsPlayerInDruidForm(player) && !HasActiveShamanOrWarlockForm(player))
            {
                player->SetDisplayId(player->GetNativeDisplayId());
            }

            handler->SendSysMessage("Forma de personaje DESACTIVADA. Modelo nativo restaurado.");
            return true;
        }

        // Seleccionar o asignar un displayId directo por su ID: ".character_form id <displayId>"
        if (argStr.rfind("id ", 0) == 0)
        {
            std::string rawId = TrimString(argStr.substr(3));
            if (rawId.empty())
            {
                handler->SendSysMessage("Uso: .character_form id <displayId>");
                return true;
            }

            char* endPtr = nullptr;
            unsigned long customId = std::strtoul(rawId.c_str(), &endPtr, 10);
            if (endPtr == rawId.c_str())
            {
                handler->SendSysMessage("DisplayID invalido.");
                return true;
            }

            data.displayId = static_cast<uint32>(customId);
            data.enabled = true;
            SavePlayerFormToDB(guid, data);
            ApplyCharacterFormNow(player, false);

            handler->PSendSysMessage("Forma de personaje establecida a DisplayID {} y ACTIVADA.", data.displayId);
            return true;
        }

        // Selección numérica del menú (igual que en mod-druid-forms): ".character_form <numero>"
        char* endPtr = nullptr;
        long choice = std::strtol(argStr.c_str(), &endPtr, 10);
        if (endPtr == argStr.c_str() || *endPtr != '\0')
        {
            handler->SendSysMessage("Argumento no valido. Usa: .character_form on | off | <numero> | id <displayId>");
            return true;
        }

        std::vector<CharacterFormOption> options = GetAvailableOptionsForPlayer(player);
        int index = static_cast<int>(choice) - 1;
        if (index < 0 || index >= static_cast<int>(options.size()))
        {
            handler->SendSysMessage("Numero de opcion fuera de rango.");
            return true;
        }

        data.displayId = options[index].displayId;
        data.enabled = true;
        SavePlayerFormToDB(guid, data);
        ApplyCharacterFormNow(player, false);

        handler->PSendSysMessage("Forma seleccionada: {} (DisplayID: {}) - ACTIVADA.",
            options[index].name, data.displayId);
        return true;
    }
};

void AddSC_mod_character_form()
{
    new CharacterFormWorldScript();
    new CharacterFormPlayerScript();
    new CharacterFormUnitScript();
    new CharacterFormCommandScript();
}