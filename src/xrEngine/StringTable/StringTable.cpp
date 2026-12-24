#include "stdafx.h"
#include "StringTable.h"
#if defined(XR_PLATFORM_ANDROID)
#include "xr_input.h"
#endif

#include "xr_level_controller.h"

#include "xrCore/XML/XMLDocument.hpp"
#include "xrCore/Threading/ParallelForEach.hpp"

constexpr pcstr OPENXRAY_XML = "openxray.xml";

CStringTable& StringTable()
{
    static CStringTable string_table;
    return string_table;
}

std::mutex CStringTable::pDataMutex;
xr_unique_ptr<STRING_TABLE_DATA> CStringTable::pData{};
u32 CStringTable::LanguageID = std::numeric_limits<u32>::max();
string32 CStringTable::LanguageIDInLTX{};
xr_vector<xr_token> CStringTable::languagesToken;

void CStringTable::Destroy()
{
    pData.reset(nullptr);

    for (auto& token : languagesToken)
    {
        auto tokenName = const_cast<char*>(token.name);
        xr_free(tokenName);
    }

    languagesToken.clear();
}

void CStringTable::rescan()
{
    if (!pData)
    {
        Destroy();
        Init();
    }
}

void CStringTable::Init()
{
    if (pData)
        return;

    ZoneScoped;

    pData = xr_make_unique<STRING_TABLE_DATA>();

    FillLanguageToken();
    SetLanguage();

    FS_FileSet fset;
    string_path files_mask;
    xr_sprintf(files_mask, "text" DELIMITER "%s" DELIMITER "*.xml", pData->m_sLanguage.c_str());
    FS.file_list(fset, "$game_config$", FS_ListFiles, files_mask);

    xr_parallel_for_each(fset, [this](const FS_File& it)
    {
        string_path fn, ext;
        _splitpath(it.name.c_str(), nullptr, nullptr, fn, ext);
        xr_strcat(fn, ext);

#if defined(XR_PLATFORM_ANDROID)
        // The port's files (ui_st_touch*.xml) are read below, once, after everything else.
        if (0 == strncmp(fn, "ui_st_touch", 11))
            return;
#endif
        Load(fn);
    });

#if defined(XR_PLATFORM_ANDROID)
    // Строки порта (ui_st_touch.xml) перекрывают одноимённые строки игры
    // («Выйти в Windows» -> «Выйти из игры»). Файлы выше читаются параллельно
    // и в случайном порядке, поэтому файл порта -- отдельно, последним.
    // It used to be read in the parallel pass as well and then again here,
    // which logged every one of its strings as a duplicate.
    {
        // ui_st_touch.xml -- общий файл порта, ui_st_touch_<что>.xml -- строки отдельной игры (тексты из
        // Enhanced Edition для ТЧ): тоже поверх строк игры.
        FS_FileSet port;
        string_path mask;
        xr_sprintf(mask, "text" DELIMITER "%s" DELIMITER "ui_st_touch*.xml", pData->m_sLanguage.c_str());
        FS.file_list(port, "$game_config$", FS_ListFiles, mask);
        for (const FS_File& it : port)
        {
            string_path fn, ext;
            _splitpath(it.name.c_str(), nullptr, nullptr, fn, ext);
            xr_strcat(fn, ext);
            Load(fn, nullptr, true);
        }
    }
    // Язык текста выбран папкой архива (localization/<код>). Если в архиве
    // тексты лежат под другим кодом (украинский GSC -- в text/rus), строки
    // порта для выбранного языка всё равно берём из text/<код> -- поверх.
    if (g_android_text_lang[0] && xr_strcmp(pData->m_sLanguage, g_android_text_lang) != 0)
    {
        FS_FileSet own;
        string_path mask;
        xr_sprintf(mask, "text" DELIMITER "%s" DELIMITER "*.xml", g_android_text_lang);
        FS.file_list(own, "$game_config$", FS_ListFiles, mask);
        for (const FS_File& it : own)
        {
            string_path fn, ext;
            _splitpath(it.name.c_str(), nullptr, nullptr, fn, ext);
            xr_strcat(fn, ext);
            Load(fn, g_android_text_lang, true);
        }
    }
    // Моды («Повелитель Зоны», Faction Commander) и прочее, чего нет на
    // выбранном языке, -- запасным языком, а не голыми идентификаторами.
    // Сначала английский: в шрифтах латинских языков нет кириллицы, и русская
    // строка там вышла бы пустой. Затем русский -- для того, чего нет нигде.
    const auto fallback = [&](pcstr lang) {
        if (xr_strcmp(pData->m_sLanguage, lang) == 0)
            return;
        FS_FileSet files;
        string_path mask;
        xr_sprintf(mask, "text" DELIMITER "%s" DELIMITER "*.xml", lang);
        FS.file_list(files, "$game_config$", FS_ListFiles, mask);
        for (const FS_File& it : files)
        {
            string_path fn, ext;
            _splitpath(it.name.c_str(), nullptr, nullptr, fn, ext);
            xr_strcat(fn, ext);
            Load(fn, lang, false);
        }
    };
    if (xr_strcmp(pData->m_sLanguage, "rus") != 0)
        fallback("eng");
    fallback("rus");
#endif

    if (!translate("st_currency", pData->m_sCurrency) &&
        !translate("ui_st_money_descr", pData->m_sCurrency) && // OGSR
        !translate("ui_st_money_regional", pData->m_sCurrency)) // xp-dev
    {
        pData->m_sCurrency = pSettingsOpenXRay->read_if_exists<pcstr>("gameplay", "currency", "RU");
    }

#ifndef MASTER_GOLD
    Msg("StringTable: loaded %d files", fset.size());
#endif
}

void CStringTable::FillLanguageToken()
{
    ZoneScoped;

    languagesToken.clear();

    string_path path;
    FS.update_path(path, _game_config_, "text" DELIMITER);
    auto languages = FS.file_list_open(path, FS_ListFolders | FS_RootOnly);

    const bool localizationPresent = languages != nullptr;

    // We must warn about lack of localization
    // However we can work without it
    VERIFY(localizationPresent);
    if (localizationPresent)
    {
        int i = 0;
        for (const auto& language : *languages)
        {
            const auto pos = strchr(language, _DELIMITER);
            *pos = '\0'; // we don't need that backslash in the end

            // Skip map_desc folder
            if (0 == xr_strcmp(language, "map_desc"))
                continue;

            bool shouldSkip = false;

            // Open current language folder
            string_path folder;
            strconcat(sizeof(folder), folder, path, language, DELIMITER);
            auto files = FS.file_list_open(folder, FS_ListFiles | FS_RootOnly);

            // Skip empty folder
            if (!files || files->empty())
                shouldSkip = true;

            // Skip folder with only openxray.xml file in it
            // It's important to have 'else if' instead of simple 'if'
            else if (files->size() == 1 && xr_strcmp(files->at(0), OPENXRAY_XML) == 0)
                shouldSkip = true;

            // Don't forget to close opened folder
            FS.file_list_close(files);

            if (shouldSkip)
                continue;

            // Finally, we can add language
            languagesToken.emplace_back(xr_strdup(language), i++); // It's important to have postfix increment!
        }
        FS.file_list_close(languages);
    }

    languagesToken.emplace_back(nullptr, -1);
}

void CStringTable::SetLanguage()
{
    cpcstr defined_language_raw = pSettings->r_string("string_table", "language");
    cpcstr defined_prefix   = pSettings->r_string("string_table", "font_prefix");
    // localization.ltx мода с пустым «language =»: r_string даёт нулевой указатель, и дальше вылет (4a5e3d).
    cpcstr defined_language = (defined_language_raw && *defined_language_raw) ? defined_language_raw : "rus";

    // Before introducing a console command to change the language,
    // mods used to change localization.ltx. We detect that
    // by saving the last value in LanguageIDInLTX
#if defined(XR_PLATFORM_ANDROID)
    // На Android язык выбирается архивом (localization/<код>, language.ltx),
    // и localization.ltx -- от него. g_language из user.ltx его не перебивает:
    // иначе на время сменялся язык, шрифты создавались без суффикса _west,
    // и французские «é», «è» рисовались кириллицей.
    constexpr bool use_console_language = false;
#else
    constexpr bool use_console_language = true;
#endif
    if (use_console_language && LanguageID != std::numeric_limits<u32>::max() &&
        xr_strcmp(LanguageIDInLTX, defined_language) == 0)
    {
        pData->m_sLanguage = languagesToken.at(LanguageID).name;

        if (0 == xr_strcmp(pData->m_sLanguage, defined_language))
            pData->m_fontPrefix = defined_prefix;
        else
        {
            pData->m_fontPrefix = nullptr;

            constexpr std::tuple<pcstr, pcstr> known_prefixes[] =
            {
                { "fra", "_west" },
                { "ger", "_west" },
                { "ita", "_west" },
                { "spa", "_west" },
                { "pol", "_cent" },
                { "cze", "_cent" },
            };
            for (const auto [language, prefix] : known_prefixes)
            {
                if (0 == xr_strcmp(pData->m_sLanguage, language))
                    pData->m_fontPrefix = prefix;
            }
        }
    }
    else
    {
        pData->m_sLanguage  = defined_language;
        pData->m_fontPrefix = defined_prefix;

        const auto it = std::find_if(languagesToken.begin(), languagesToken.end(), [](const xr_token& token)
        {
            return token.name && token.name == pData->m_sLanguage;
        });

#if defined(XR_PLATFORM_ANDROID)
        // Мод привёз свой localization.ltx с пустым или чужим языком (бета-тест 27.10, «Oblivion Lost Remake», «Золотой шар»):
        // прежде ASSERT закрывал игру на старте. Берём язык, выбранный в лаунчере, иначе первый известный.
        if (it == languagesToken.end())
        {
            extern XRCORE_API string32 g_android_text_lang;
            Msg("! localization.ltx: язык '%s' неизвестен движку -- берём '%s'", pData->m_sLanguage.c_str(), g_android_text_lang);
            const xr_token* pick = nullptr;
            for (const xr_token& tk : languagesToken)
            {
                if (!tk.name)
                    continue;
                if (!pick)
                    pick = &tk;
                if (0 == xr_strcmp(tk.name, g_android_text_lang))
                {
                    pick = &tk;
                    break;
                }
            }
            if (pick)
            {
                pData->m_sLanguage = pick->name;
                if (!defined_prefix || !*defined_prefix)
                    pData->m_fontPrefix = nullptr;
                LanguageID = pick->id;
            }
        }
        else
            LanguageID = it->id;
#else
        R_ASSERT3(it != languagesToken.end(), "Check localization.ltx! Current language: ", pData->m_sLanguage.c_str());
        if (it != languagesToken.end())
            LanguageID = it->id;
#endif
    }
    xr_strcpy(LanguageIDInLTX, defined_language);
}

shared_str CStringTable::GetCurrentLanguage() const
{
    return pData ? pData->m_sLanguage : nullptr;
}

shared_str CStringTable::GetCurrentFontPrefix() const
{
    return pData ? pData->m_fontPrefix : nullptr;
}

shared_str CStringTable::GetCurrency() const
{
    return pData ? pData->m_sCurrency : "RU";
}

xr_token* CStringTable::GetLanguagesToken() const { return languagesToken.data(); }

void CStringTable::Load(LPCSTR xml_file_full, pcstr other_language, bool override_existing)
{
    ZoneScoped;

    XMLDocument uiXml;
    string_path _s;
    strconcat(sizeof(_s), _s, "text" DELIMITER, other_language ? other_language : pData->m_sLanguage.c_str());

    uiXml.Load(CONFIG_PATH, _s, xml_file_full);

    //общий список всех записей таблицы в файле
    const size_t string_num = uiXml.GetNodesNum(uiXml.GetRoot(), "string");

    for (size_t i = 0; i < string_num; ++i)
    {
        LPCSTR string_name = uiXml.ReadAttrib(uiXml.GetRoot(), "string", i, "id", NULL);
        LPCSTR string_text = uiXml.Read(uiXml.GetRoot(), "string:text", i, NULL);

        if (!string_text)
        {
#ifndef MASTER_GOLD
            Msg("! [%s] string table entry[%s] doesn't have a translation (no 'text' tag)", xml_file_full, string_name);
#endif
            continue;
        }

        [[maybe_unused]] bool duplicate{};
        const STRING_VALUE str_val = ParseLine(string_text); // NOLINT
        {
            std::lock_guard guard{ pDataMutex };
            // Запасной язык только дополняет -- переведённое не трогаем.
            if (other_language && !override_existing &&
                pData->m_StringTable.find(string_name) != pData->m_StringTable.end())
                continue;
#ifndef MASTER_GOLD
            duplicate = pData->m_StringTable.find(string_name) != pData->m_StringTable.end();
#endif
            pData->m_StringTable[string_name] = str_val;
        }
#ifndef MASTER_GOLD
#if defined(XR_PLATFORM_ANDROID)
        // A deliberate override is not a duplicate: the port's own strings, and
        // the chosen text language read over another one.
        if (duplicate && override_existing &&
            (other_language || 0 == xr_stricmp(xml_file_full, "ui_st_touch.xml")))
            duplicate = false;
#endif
        if (duplicate)
            Msg("~ duplicate string table id [%s]", string_name);
#endif
    }
}

#if defined(XR_PLATFORM_ANDROID)
bool CStringTable::translate_ref(const STRING_ID& str_id, STRING_VALUE& out) const
{
    static STRING_TABLE_MAP table;
    static bool loaded = false;
    static std::mutex mutex;
    std::lock_guard guard{ mutex };
    if (!loaded)
    {
        loaded = true;
        FS_FileSet files;
        FS.file_list(files, "$game_config$", FS_ListFiles, "text" DELIMITER "rus_ref" DELIMITER "*.xml");
        for (const FS_File& it : files)
        {
            string_path fn, ext;
            _splitpath(it.name.c_str(), nullptr, nullptr, fn, ext);
            xr_strcat(fn, ext);
            XMLDocument xml;
            xml.Load(CONFIG_PATH, "text" DELIMITER "rus_ref", fn);
            const size_t num = xml.GetNodesNum(xml.GetRoot(), "string");
            for (size_t i = 0; i < num; ++i)
            {
                const pcstr id = xml.ReadAttrib(xml.GetRoot(), "string", i, "id", nullptr);
                const pcstr text = xml.Read(xml.GetRoot(), "string:text", i, nullptr);
                if (id && text)
                    table[id] = ParseLine(text);
            }
        }
        Msg("* StringTable: для сверки имён -- %zu русских строк", table.size());
    }
    const auto it = table.find(str_id);
    if (it == table.end())
        return false;
    out = it->second;
    return true;
}
#endif

void CStringTable::ReloadLanguage()
{
    if (0 == xr_strcmp(languagesToken.at(LanguageID).name, pData->m_sLanguage.c_str()))
        return;

    Destroy();
    Init();
}

STRING_VALUE CStringTable::ParseLine(pcstr str)
{
    ZoneScoped;

    constexpr char   ACTION_STR[]     = "$$ACTION_";
    constexpr size_t ACTION_STR_LEN   = std::size(ACTION_STR) - 1;

    constexpr char   ACTION_STR_END[] = "$$";
    constexpr size_t ACTION_STR_END_LEN = std::size(ACTION_STR_END) - 1;

    xr_string string{ str };
    string.erase(std::remove_if(string.begin(), string.end(), [](char ch)
    {
        VERIFY2(ch != GAME_ACTION_MARK,"Using of escape symbol is not allowed in localization.");
        return ch == GAME_ACTION_MARK;
    }), string.end());

    size_t actionStartPos = 0;

    while ((actionStartPos = string.find(ACTION_STR, actionStartPos)) != xr_string::npos)
    {
        const size_t actionEndPos = string.find(ACTION_STR_END, actionStartPos + ACTION_STR_LEN);
        const xr_string actionName = string.substr(actionStartPos + ACTION_STR_LEN, actionEndPos - (actionStartPos + ACTION_STR_LEN));

        if (const auto action = ActionNameToPtr(actionName.c_str())) // if exist, get bindings
        {
            static_assert(kLASTACTION < type_max<u8>, "Modify the code to have more than 255 actions.");
            const char actionCode[] = { GAME_ACTION_MARK, (char)action->id, '\0' };
            string.replace(actionStartPos, actionEndPos + ACTION_STR_END_LEN - actionStartPos, actionCode);
            actionStartPos += std::size(actionCode) - 1;
        }
        else // skip
        {
            actionStartPos = actionEndPos + ACTION_STR_END_LEN;
        }
    }

    return { string.c_str() };
}

STRING_VALUE CStringTable::translate(const STRING_ID& str_id) const
{
    if (!pData)
        return str_id;

#if defined(XR_PLATFORM_ANDROID)
    // Экран загрузки в сенсорном режиме просит «Нажмите, чтобы продолжить», а не «любую клавишу».
    if (str_id.size() && pInput && pInput->TouchIsPrimary() && 0 == xr_strcmp(str_id.c_str(), "st_press_any_key"))
    {
        const auto touch = pData->m_StringTable.find("st_press_touch_continue");
        if (touch != pData->m_StringTable.end())
            return touch->second;
    }
#endif

    if (pData->m_StringTable.find(str_id) != pData->m_StringTable.end())
        return pData->m_StringTable[str_id];
    return str_id;
}

STRING_VALUE CStringTable::translate(const STRING_ID& str_id, const STRING_ID& str_id2) const
{
    STRING_VALUE out = str_id;
    if (!translate(str_id, out))
        translate(str_id2, out);
    return out;
}

bool CStringTable::translate(const STRING_ID& str_id, STRING_VALUE& out) const
{
    if (!pData)
        return false;

    if (pData->m_StringTable.find(str_id) != pData->m_StringTable.end())
    {
        out = pData->m_StringTable[str_id];
        return true;
    }
    return false;
}

bool CStringTable::has_translation(const STRING_ID& str_id) const
{
    if (!pData)
        return false;

    return pData->m_StringTable.find(str_id) != pData->m_StringTable.end();
}
