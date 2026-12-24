////////////////////////////////////////////////////////////////////////////
// Module : line_edit_control.cpp
// Created : 21.02.2008
// Author : Evgeniy Sokolov
// Description : line edit control class implementation
////////////////////////////////////////////////////////////////////////////

#include "stdafx.h"
#include "line_edit_control.h"

#include "xrCore/os_clipboard.h"
#include "xrCore/buffer_vector.h"
#include "xrCore/Text/StringConversion.hpp"
#include "Common/object_broker.h"
#include "xr_input.h"

#include "edit_actions.h"

#include <SDL.h>

#include <locale>

ENGINE_API float g_console_sensitive = 0.15f;


#if defined(XR_PLATFORM_ANDROID)
#include <jni.h>
#include <SDL_system.h>

// Поле ввода над экранной клавиатурой (MainActivity.imeShow/imeHide/imeTakeText, ImeOverlay.kt): текст набирают в
// настоящем поле Android, а движок раз в кадр забирает его целиком. Прежде клавиатура видела невидимое поле SDL,
// и до игры доходила только разница -- стирания и буквы; подсказки Т9 её ломали (14.10).
namespace
{
text_editor::line_edit_control* s_ime_owner = nullptr;
// Кадр, в который владелец поля последний раз обновлялся (on_frame); 0 -- не обновлялся ни разу (консоль).
u32 s_ime_owner_frame = 0;

xr_string cp1251_to_utf8(pcstr text)
{
    xr_string out;
    for (const u8* p = (const u8*)text; *p; ++p)
    {
        u32 cp = *p;
        if (cp >= 0xC0)
            cp = 0x410 + (cp - 0xC0); // А..я
        else if (cp == 0xA8)
            cp = 0x401; // Ё
        else if (cp == 0xB8)
            cp = 0x451; // ё
        else if (cp >= 0x80)
            continue; // прочие знаки windows-1251 в поле ввода не бывают
        if (cp < 0x80)
            out += char(cp);
        else
        {
            out += char(0xC0 | (cp >> 6));
            out += char(0x80 | (cp & 0x3F));
        }
    }
    return out;
}

JNIEnv* ime_env(jobject& activity)
{
    auto* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    activity = env ? static_cast<jobject>(SDL_AndroidGetActivity()) : nullptr;
    return activity ? env : nullptr;
}

void ime_call(pcstr method, pcstr arg)
{
    jobject activity;
    JNIEnv* env = ime_env(activity);
    if (!env)
        return;
    jclass cls = env->GetObjectClass(activity);
    if (arg)
    {
        if (jmethodID id = env->GetMethodID(cls, method, "(Ljava/lang/String;)V"))
        {
            jstring s = env->NewStringUTF(arg);
            env->CallVoidMethod(activity, id, s);
            env->DeleteLocalRef(s);
        }
    }
    else if (jmethodID id = env->GetMethodID(cls, method, "()V"))
        env->CallVoidMethod(activity, id);
    if (env->ExceptionCheck())
        env->ExceptionClear();
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
}

// Новый текст поля, если он изменился с прошлого раза.
bool ime_take(xr_string& out)
{
    jobject activity;
    JNIEnv* env = ime_env(activity);
    if (!env)
        return false;
    bool got = false;
    jclass cls = env->GetObjectClass(activity);
    if (jmethodID id = env->GetMethodID(cls, "imeTakeText", "()Ljava/lang/String;"))
    {
        if (auto s = static_cast<jstring>(env->CallObjectMethod(activity, id)))
        {
            if (pcstr utf = env->GetStringUTFChars(s, nullptr))
            {
                out = utf;
                got = true;
                env->ReleaseStringUTFChars(s, utf);
            }
            env->DeleteLocalRef(s);
        }
    }
    if (env->ExceptionCheck())
    {
        env->ExceptionClear();
        got = false;
    }
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
    return got;
}

bool ime_wanted() { return pInput && pInput->TouchIsPrimary(); }
} // namespace

// Раз в кадр (CInput::OnFrame): поле, которое перестало обновляться -- окно с ним закрыли или спрятали, не отпустив
// ввод (выход из окна сохранения), -- больше не владеет полосой над клавиатурой, она прячется вместе с клавиатурой
// (решение пользователя 20.10). Владелец, который не обновлялся ни разу (консоль), не проверяется.
ENGINE_API void line_edit_ime_watchdog()
{
    if (s_ime_owner && s_ime_owner_frame && Device.dwFrame - s_ime_owner_frame > 5)
    {
        s_ime_owner = nullptr;
        s_ime_owner_frame = 0;
        ime_call("imeHide", nullptr);
    }
}

// Консоль -- окно ImGui, своего line_edit_control у неё нет, а при управлении пальцем ввод SDL выключен
// (CInput::EnableTextInput): без этих вызовов кнопка «Консоль» открывала консоль без клавиатуры (бетатестер, 22.10).
ENGINE_API bool android_ime_wanted() { return ime_wanted(); }

ENGINE_API void android_ime_show(pcstr text_cp1251)
{
    s_ime_owner = nullptr;
    s_ime_owner_frame = 0;
    ime_call("imeShow", cp1251_to_utf8(text_cp1251 ? text_cp1251 : "").c_str());
}

// Как android_ime_show, но открытую клавиатуру не трогает (поле не перезаписывается набираемым текстом).
ENGINE_API void android_ime_show_if_hidden(pcstr text_cp1251)
{
    s_ime_owner = nullptr;
    s_ime_owner_frame = 0;
    ime_call("imeShowIfHidden", cp1251_to_utf8(text_cp1251 ? text_cp1251 : "").c_str());
}

ENGINE_API void android_ime_hide()
{
    if (!s_ime_owner)
        ime_call("imeHide", nullptr);
}

ENGINE_API bool android_ime_take(xr_string& text_cp1251)
{
    if (s_ime_owner)
        return false;
    xr_string utf;
    if (!ime_take(utf))
        return false;
    text_cp1251 = Utf8ToCp1251(utf.c_str());
    return true;
}
#endif

namespace text_editor
{
static bool terminate_char(char c, bool check_space = false)
{
    switch (c)
    {
    case ' ': return check_space;
    case '(':
    case ')':
    case '{':
    case '}':
    case '[':
    case ']':
    case '<':
    case '>':
    case '\'':
    case '\"':
    case '=':
    case '+':
    case '-':
    case '*':
    case '\\':
    case '/':
    case '&':
    case '|':
    case '!':
    case '@':
    case '#':
    case '~':
    case '`':
    case '$':
    case '%':
    case '^':
    case ':':
    case ';':
    case '?':
    case ',':
    case '.':
    case '_': return true;
    }
    return false;
}

// -------------------------------------------------------------------------------------------------

line_edit_control::line_edit_control(size_t str_buffer_size)
{
    m_edit_str = nullptr;
    m_inserted = nullptr;
    m_undo_buf = nullptr;
    m_buf0 = nullptr;
    m_buf1 = nullptr;
    m_buf2 = nullptr;
    m_buf3 = nullptr;

    for (auto& action : m_actions)
        action = nullptr;

    init(str_buffer_size);

    update_key_states();
}

line_edit_control::~line_edit_control()
{
#if defined(XR_PLATFORM_ANDROID)
    if (s_ime_owner == this)
    {
        s_ime_owner = nullptr;
        ime_call("imeHide", nullptr);
    }
#endif
    xr_free(m_edit_str);
    xr_free(m_inserted);
    xr_free(m_undo_buf);
    xr_free(m_buf0);
    xr_free(m_buf1);
    xr_free(m_buf2);
    xr_free(m_buf3);

    size_t const array_size = sizeof(m_actions) / sizeof(m_actions[0]);
    buffer_vector<Base*> actions(m_actions, array_size, &m_actions[0], &m_actions[0] + array_size);
    std::sort(actions.begin(), actions.end());
    actions.erase(std::unique(actions.begin(), actions.end()), actions.end());
    delete_data(actions);
}

void line_edit_control::update_key_states()
{
    m_key_state.zero();

    set_key_state(ks_LShift, pInput->iGetAsyncKeyState(SDL_SCANCODE_LSHIFT));
    set_key_state(ks_RShift, pInput->iGetAsyncKeyState(SDL_SCANCODE_RSHIFT));
    set_key_state(ks_LCtrl, pInput->iGetAsyncKeyState(SDL_SCANCODE_LCTRL));
    set_key_state(ks_RCtrl, pInput->iGetAsyncKeyState(SDL_SCANCODE_RCTRL));
    set_key_state(ks_LAlt, pInput->iGetAsyncKeyState(SDL_SCANCODE_LALT));
    set_key_state(ks_RAlt, pInput->iGetAsyncKeyState(SDL_SCANCODE_RALT));
    set_key_state(ks_CapsLock, SDL_GetModState() & KMOD_CAPS);
}

void line_edit_control::clear_states()
{
    m_edit_str[0] = 0;
    clear_inserted();
    m_undo_buf[0] = 0;

    m_buf0[0] = 0;
    m_buf1[0] = 0;
    m_buf2[0] = 0;
    m_buf3[0] = 0;

    m_cur_pos = 0;
    m_inserted_pos = 0;
    m_select_start = 0;
    m_p1 = 0;
    m_p2 = 0;

    m_accel = 1.0f;
    m_cur_time = 0.0f;
    m_rep_time = 0.0f;
    m_last_frame_time = 0;
    m_last_key_time = 0.0f;
    m_last_changed_frame = 0;

    m_hold_mode = false;
    m_insert_mode = false;
    m_repeat_mode = false;
    m_mark = false;
    m_cursor_view = false;
    m_need_update = false;
    m_unselected_mode = false;

    update_key_states();
}

void line_edit_control::on_ir_capture()
{
    pInput->EnableTextInput();
#if defined(XR_PLATFORM_ANDROID)
    if (ime_wanted())
    {
        s_ime_owner = this;
        s_ime_owner_frame = 0;
        ime_call("imeShow", cp1251_to_utf8(m_edit_str).c_str());
    }
#endif
}

void line_edit_control::show_keyboard()
{
    pInput->ShowScreenKeyboard();
#if defined(XR_PLATFORM_ANDROID)
    if (ime_wanted())
    {
        s_ime_owner = this;
        s_ime_owner_frame = 0;
        ime_call("imeShow", cp1251_to_utf8(m_edit_str).c_str());
    }
#endif
}

void line_edit_control::on_ir_release()
{
    pInput->DisableTextInput();
#if defined(XR_PLATFORM_ANDROID)
    if (s_ime_owner == this)
    {
        s_ime_owner = nullptr;
        ime_call("imeHide", nullptr);
    }
#endif
}

void line_edit_control::init(size_t str_buffer_size, init_mode mode)
{
    m_buffer_size = str_buffer_size;
    clamp<size_t>(m_buffer_size, MIN_BUF_SIZE, MAX_BUF_SIZE);

    xr_free(m_edit_str);
    m_edit_str = (pstr)xr_malloc(m_buffer_size * sizeof(char));
    xr_free(m_inserted);
    m_inserted = (pstr)xr_malloc(m_buffer_size * sizeof(char));
    xr_free(m_undo_buf);
    m_undo_buf = (pstr)xr_malloc(m_buffer_size * sizeof(char));

    xr_free(m_buf0);
    m_buf0 = (pstr)xr_malloc(m_buffer_size * sizeof(char));
    xr_free(m_buf1);
    m_buf1 = (pstr)xr_malloc(m_buffer_size * sizeof(char));
    xr_free(m_buf2);
    m_buf2 = (pstr)xr_malloc(m_buffer_size * sizeof(char));
    xr_free(m_buf3);
    m_buf3 = (pstr)xr_malloc(m_buffer_size * sizeof(char));

    clear_states();

    for (auto& action : m_actions)
        xr_delete(action);

    m_current_mode = mode;
    if (mode == im_read_only)
    {
        assign_callback(SDL_SCANCODE_A, ks_Ctrl, Callback(this, &line_edit_control::select_all_buf));
        assign_callback(SDL_SCANCODE_C, ks_Ctrl, Callback(this, &line_edit_control::copy_to_clipboard));
        assign_callback(SDL_SCANCODE_INSERT, ks_Ctrl, Callback(this, &line_edit_control::copy_to_clipboard));

        assign_callback(SDL_SCANCODE_HOME, ks_free, Callback(this, &line_edit_control::move_pos_home));
        assign_callback(SDL_SCANCODE_END, ks_free, Callback(this, &line_edit_control::move_pos_end));
        assign_callback(SDL_SCANCODE_LEFT, ks_free, Callback(this, &line_edit_control::move_pos_left));
        assign_callback(SDL_SCANCODE_RIGHT, ks_free, Callback(this, &line_edit_control::move_pos_right));
        assign_callback(SDL_SCANCODE_LEFT, ks_Ctrl, Callback(this, &line_edit_control::move_pos_left_word));
        assign_callback(SDL_SCANCODE_RIGHT, ks_Ctrl, Callback(this, &line_edit_control::move_pos_right_word));
    }
    else
    {
        assign_callback(SDL_SCANCODE_INSERT, ks_free, Callback(this, &line_edit_control::flip_insert_mode));
        assign_callback(SDL_SCANCODE_A, ks_Ctrl, Callback(this, &line_edit_control::select_all_buf));
        assign_callback(SDL_SCANCODE_Z, ks_Ctrl, Callback(this, &line_edit_control::undo_buf));

        assign_callback(SDL_SCANCODE_C, ks_Ctrl, Callback(this, &line_edit_control::copy_to_clipboard));
        assign_callback(SDL_SCANCODE_V, ks_Ctrl, Callback(this, &line_edit_control::paste_from_clipboard));
        assign_callback(SDL_SCANCODE_X, ks_Ctrl, Callback(this, &line_edit_control::cut_to_clipboard));

        assign_callback(SDL_SCANCODE_INSERT, ks_Ctrl, Callback(this, &line_edit_control::copy_to_clipboard));
        assign_callback(SDL_SCANCODE_INSERT, ks_Shift, Callback(this, &line_edit_control::paste_from_clipboard));
        assign_callback(SDL_SCANCODE_DELETE, ks_Shift, Callback(this, &line_edit_control::cut_to_clipboard));

        assign_callback(SDL_SCANCODE_HOME, ks_free, Callback(this, &line_edit_control::move_pos_home));
        assign_callback(SDL_SCANCODE_END, ks_free, Callback(this, &line_edit_control::move_pos_end));
        assign_callback(SDL_SCANCODE_LEFT, ks_free, Callback(this, &line_edit_control::move_pos_left));
        assign_callback(SDL_SCANCODE_RIGHT, ks_free, Callback(this, &line_edit_control::move_pos_right));
        assign_callback(SDL_SCANCODE_LEFT, ks_Ctrl, Callback(this, &line_edit_control::move_pos_left_word));
        assign_callback(SDL_SCANCODE_RIGHT, ks_Ctrl, Callback(this, &line_edit_control::move_pos_right_word));

        assign_callback(SDL_SCANCODE_BACKSPACE, ks_free, Callback(this, &line_edit_control::delete_selected_back));
        assign_callback(SDL_SCANCODE_DELETE, ks_free, Callback(this, &line_edit_control::delete_selected_forward));
        assign_callback(SDL_SCANCODE_BACKSPACE, ks_Ctrl, Callback(this, &line_edit_control::delete_word_back));
        assign_callback(SDL_SCANCODE_DELETE, ks_Ctrl, Callback(this, &line_edit_control::delete_word_forward));

        assign_callback(SDL_SCANCODE_LSHIFT, ks_Ctrl, Callback(this, &line_edit_control::SwitchKL));
        assign_callback(SDL_SCANCODE_LSHIFT, ks_Alt, Callback(this, &line_edit_control::SwitchKL));
    } // if mode

    create_key_state(SDL_SCANCODE_LSHIFT, ks_LShift);
    create_key_state(SDL_SCANCODE_RSHIFT, ks_RShift);
    create_key_state(SDL_SCANCODE_LCTRL, ks_LCtrl);
    create_key_state(SDL_SCANCODE_RCTRL, ks_RCtrl);
    create_key_state(SDL_SCANCODE_LALT, ks_LAlt);
    create_key_state(SDL_SCANCODE_RALT, ks_RAlt);
}

void line_edit_control::create_key_state(int const dik, key_state state)
{
    Base* prev = m_actions[dik];
    // if ( m_actions[dik] )
    //{
    // xr_delete( m_actions[dik] );
    //}
    m_actions[dik] = xr_new<text_editor::key_state_base>(state, prev);
}

void line_edit_control::assign_callback(int const dik, key_state state, Callback const& callback)
{
    VERIFY(dik < CInput::COUNT_KB_BUTTONS);
    Base* prev_action = m_actions[dik];
    m_actions[dik] = xr_new<text_editor::callback_base>(callback, state);
    m_actions[dik]->on_assign(prev_action);
}

void line_edit_control::remove_callback(int dik)
{
    VERIFY(dik < CInput::COUNT_KB_BUTTONS);
    if (dik < CInput::COUNT_KB_BUTTONS)
        xr_delete(m_actions[dik]);
}

void line_edit_control::insert_character(char c)
{
    VERIFY(m_inserted_pos < (m_buffer_size - 1 /*trailing zero*/));
    m_inserted[m_inserted_pos    ] = c;
    m_inserted[m_inserted_pos + 1] = 0;
    m_inserted_pos++;
}

void line_edit_control::clear_inserted() { m_inserted[0] = m_inserted[1] = 0; m_inserted_pos = 0; }
bool line_edit_control::empty_inserted() const { return m_inserted_pos == 0; }
void line_edit_control::set_edit(pcstr str)
{
    size_t str_size = xr_strlen(str);
    clamp<size_t>(str_size, 0, m_buffer_size - 1);
    strncpy_s(m_edit_str, m_buffer_size, str, str_size);
    m_edit_str[str_size] = 0;

    m_cur_pos = str_size;
    m_select_start = m_cur_pos;
    m_accel = 1.0f;
    update_bufs();
}

bool line_edit_control::char_is_allowed(char c)
{
    if (m_current_mode == im_number_only)
    {
        switch (c)
        {
        case '7': case '8': case '9':
        case '4': case '5': case '6':
        case '1': case '2': case '3':
        case '-': case '+':
            return true;
        default:
            return false;
        }
    }
    switch (c)
    {
    case '\'': case '\"': // ' and "
    case '\\': case '/':  // \ and /
    case '<': case '>':   // < and >
    case '?': case '|':   // ? and |
    case ';': case ':':   // ; and :
    case '@': case '#':   // @ and #
    case '$': case '%':   // $ and %
    case '^': case '&':   // ^ and &
    case '*': case '=':   // * and =
        return m_current_mode != im_file_name_mode;
    }
    return true;
}

// ========================================================

void line_edit_control::on_key_press(int dik)
{
    if (CInput::COUNT_KB_BUTTONS <= dik)
    {
        return;
    }
    if (!m_hold_mode)
    {
        m_last_key_time = 0.0f;
        m_accel = 1.0f;
    }
    m_mark = true;

    clamp_cur_pos();
    clear_inserted();
    compute_positions();

    if (m_actions[dik])
    {
        m_actions[dik]->on_key_press(this);
    }
    // ===========
    if (dik == SDL_SCANCODE_LCTRL || dik == SDL_SCANCODE_RCTRL)
    {
        m_mark = false;
    }

    m_edit_str[m_buffer_size - 1] = 0;
    clamp_cur_pos();

    add_inserted_text();
    if (m_mark && (!get_key_state(ks_Shift) || !empty_inserted()))
    {
        m_select_start = m_cur_pos;
    }
    compute_positions();

    m_repeat_mode = false;
    m_rep_time = 0.0f;

    update_key_states();
    update_bufs();
}

// -------------------------------------------------------------------------------------------------


void line_edit_control::on_text_input(const char *text)
{
    clamp_cur_pos();
    clear_inserted();
    compute_positions();

#if defined(XR_PLATFORM_ANDROID)
    // Локаль процесса на Android -- "C", и перевод через неё выбрасывал всё,
    // кроме латиницы. Строки игры -- в windows-1251: переводим сами.
    const auto str = Utf8ToCp1251(text);
#else
    static std::locale locale("");
    const auto str = StringFromUTF8(text, locale);
#endif

    for (char c : str)
    {
        if (char_is_allowed(c))
            insert_character(c);
    }
    add_inserted_text();

    m_edit_str[m_buffer_size - 1] = 0;
    m_select_start = m_cur_pos;

    update_bufs();
}

// -------------------------------------------------------------------------------------------------

void line_edit_control::on_key_hold(int dik)
{
    update_key_states();
    update_bufs();
    switch (dik)
    {
    case SDL_SCANCODE_TAB:
    case SDL_SCANCODE_LSHIFT:
    case SDL_SCANCODE_RSHIFT:
    case SDL_SCANCODE_LCTRL:
    case SDL_SCANCODE_RCTRL:
    case SDL_SCANCODE_LALT:
    case SDL_SCANCODE_RALT: return; break;
    }

    if (m_repeat_mode && m_last_key_time > 5.0f * g_console_sensitive)
    {
        float buf_time = m_rep_time;
        m_hold_mode = true;

        on_key_press(dik);

        m_hold_mode = false;
        m_rep_time = buf_time;
    }
}

void line_edit_control::on_key_release(int dik)
{
    m_accel = 1.0f;
    m_rep_time = 0.0f;
    m_last_key_time = 0.0f;

    update_key_states();
    update_bufs();
}

void line_edit_control::on_frame()
{
    update_key_states();

#if defined(XR_PLATFORM_ANDROID)
    // Поле над клавиатурой: его текст -- целиком в наше (только разрешённые знаки).
    if (s_ime_owner == this)
    {
        s_ime_owner_frame = Device.dwFrame;
        xr_string utf;
        if (ime_take(utf))
        {
            xr_string filtered;
            for (char c : Utf8ToCp1251(utf.c_str()))
                if (char_is_allowed(c))
                    filtered += c;
            if (xr_strcmp(filtered.c_str(), m_edit_str))
                set_edit(filtered.c_str());
        }
    }
#endif

    const auto fr_time = Device.dwTimeContinual;
    float dt = (fr_time - m_last_frame_time) * 0.001f;
    if (dt > 0.06666f)
    {
        dt = 0.06666f;
    }
    m_last_frame_time = fr_time;
    m_cur_time += dt;

    m_cursor_view = true;
    if (m_cur_time > 0.3f)
    {
        m_cursor_view = false;
    }
    if (m_cur_time > 0.4f)
    {
        m_cur_time = 0.0f;
    }

    m_rep_time += dt * m_accel;
    if (m_rep_time > g_console_sensitive) // 0.2
    {
        m_rep_time = 0.0f;
        m_repeat_mode = true;
        m_accel += 0.2f;
    }
    m_last_key_time += dt;

    if (m_last_changed_frame + 1 < Device.dwFrame)
    {
        m_need_update = false;
    }

    /*if ( Device.dwFrame % 100 == 0 )
    {
    Msg( " cur_time=%.2f re=%d acc=%.2f rep_time=%.2f", cur_time, bRepeat, fAccel, rep_time );
    }*/
}

void line_edit_control::update_bufs()
{
    // separate_buffer
    m_buf0[0] = 0;
    m_buf1[0] = 0;
    m_buf2[0] = 0;
    m_buf3[0] = 0;

    const size_t edit_size = xr_strlen(m_edit_str);
    const u8 ds = (m_cursor_view && m_insert_mode && m_p2 < edit_size) ? 1 : 0;
    strncpy_s(m_buf0, m_buffer_size, m_edit_str, m_cur_pos);
    strncpy_s(m_buf1, m_buffer_size, m_edit_str, m_p1);
    strncpy_s(m_buf2, m_buffer_size, m_edit_str + m_p1, m_p2 - m_p1 + ds);
    strncpy_s(m_buf3, m_buffer_size, m_edit_str + m_p2 + ds, edit_size - m_p2 - ds);

    m_need_update = true;
    m_last_changed_frame = Device.dwFrame;
    // if ( m_cursor_view ) {
    // Msg( " m_p1=%d m_p2=%d cur=%d sstart=%d", m_p1, m_p2, m_cur_pos, m_select_start ); }
}

void line_edit_control::add_inserted_text()
{
    if (empty_inserted())
    {
        return;
    }

    const size_t old_edit_size = xr_strlen(m_edit_str);
    for (size_t i = 0; i < old_edit_size; ++i)
    {
        if ((m_edit_str[i] == '\n') || (m_edit_str[i] == '\t'))
        {
            m_edit_str[i] = ' ';
        }
    }

    auto buf = (pstr)xr_alloca((m_buffer_size + 1) * sizeof(char));

    strncpy_s(buf, m_buffer_size, m_edit_str, m_p1); // part 1
    strncpy_s(m_undo_buf, m_buffer_size, m_edit_str + m_p1, m_p2 - m_p1);

    size_t new_size = xr_strlen(m_inserted);
    if (m_buffer_size - 1 < m_p1 + new_size)
    {
        m_inserted[m_buffer_size - 1 - m_p1] = 0;
        new_size = xr_strlen(m_inserted);
    }
    strncpy_s(buf + m_p1, m_buffer_size - m_p1, m_inserted, _min(new_size, m_buffer_size - m_p1)); // part 2

    const u8 ds = (m_insert_mode && m_p2 < old_edit_size) ? 1 : 0;
    strncpy_s(buf + m_p1 + new_size, m_buffer_size - (m_p1 + new_size), m_edit_str + m_p2 + ds,
        _min(old_edit_size - m_p2 - ds, m_buffer_size - m_p1 - new_size)); // part 3
    buf[m_buffer_size] = 0;

    const size_t szn = m_p1 + new_size + old_edit_size - m_p2 - ds;
    if (szn < m_buffer_size)
    {
        strncpy_s(m_edit_str, m_buffer_size, buf, szn); // part 1+2+3
        m_edit_str[m_buffer_size - 1] = 0;
        m_cur_pos = m_p1 + new_size;
    }
    clamp_cur_pos();
}

//------------------------------------------------

void line_edit_control::copy_to_clipboard()
{
    if (m_p1 >= m_p2)
    {
        return;
    }
    const size_t edit_len = xr_strlen(m_edit_str);
    auto buf = (pstr)xr_alloca((edit_len + 1) * sizeof(char));
    strncpy_s(buf, edit_len + 1, m_edit_str + m_p1, m_p2 - m_p1);
    buf[edit_len] = 0;
    os_clipboard::copy_to_clipboard(buf);
    m_mark = false;
}

void line_edit_control::paste_from_clipboard()
{
    os_clipboard::paste_from_clipboard(m_inserted, m_buffer_size - 1);
    m_inserted_pos += xr_strlen(m_inserted);
}
void line_edit_control::cut_to_clipboard()
{
    copy_to_clipboard();
    delete_selected_forward();
}

// =================================================================================================

void line_edit_control::undo_buf()
{
    xr_strcpy(m_inserted, m_buffer_size, m_undo_buf);
    m_undo_buf[0] = 0;
}

void line_edit_control::select_all_buf()
{
    m_select_start = 0;
    m_cur_pos = xr_strlen(m_edit_str);
    m_mark = false;
}

void line_edit_control::flip_insert_mode() { m_insert_mode = !m_insert_mode; }
void line_edit_control::delete_selected_back() { delete_selected(true); }
void line_edit_control::delete_selected_forward() { delete_selected(false); }
void line_edit_control::delete_selected(bool back)
{
    clamp_cur_pos();
    const size_t edit_len = xr_strlen(m_edit_str);
    if (edit_len > 0)
    {
        if (back)
        {
            u8 dp = ((m_p1 == m_p2) && m_p1 > 0) ? 1 : 0;
            strncpy_s(m_undo_buf, m_buffer_size, m_edit_str + m_p1 - dp, m_p2 - m_p1 + dp);
            strncpy_s(m_edit_str + m_p1 - dp, m_buffer_size - (m_p1 - dp), m_edit_str + m_p2, edit_len - m_p2);
            m_cur_pos = m_p1 - dp;
        }
        else
        {
            u8 dn = ((m_p1 == m_p2) && m_p2 < edit_len) ? 1 : 0;
            strncpy_s(m_undo_buf, m_buffer_size, m_edit_str + m_p1, m_p2 - m_p1 + dn);
            strncpy_s(m_edit_str + m_p1, m_buffer_size - m_p1, m_edit_str + m_p2 + dn, edit_len - m_p2 - dn);
            m_cur_pos = m_p1;
        }
        clamp_cur_pos();
    }
    m_select_start = m_cur_pos;
}

void line_edit_control::delete_word_back()
{
    bool const left_shift = get_key_state(ks_LShift);
    bool const right_shift = get_key_state(ks_RShift);
    set_key_state(ks_Shift, true);

    move_pos_left_word();
    compute_positions();
    delete_selected(true);

    set_key_state(ks_LShift, left_shift);
    set_key_state(ks_RShift, right_shift);
}

void line_edit_control::delete_word_forward()
{
    set_key_state(ks_Shift, true);
    move_pos_right_word();
    compute_positions();
    delete_selected(false);
    set_key_state(ks_Shift, false);
}

void line_edit_control::move_pos_home() { m_cur_pos = 0; }
void line_edit_control::move_pos_end() { m_cur_pos = xr_strlen(m_edit_str); }
void line_edit_control::move_pos_left()
{
    if (m_cur_pos > 0)
        --m_cur_pos;
}
void line_edit_control::move_pos_right() { ++m_cur_pos; }
void line_edit_control::move_pos_left_word()
{
    size_t i = m_cur_pos > 0 ? m_cur_pos - 1 : 0;

    while (i > 0 && m_edit_str[i] == ' ')
        --i;

    if (i > 0 && !terminate_char(m_edit_str[i]))
    {
        while (i > 0 && !terminate_char(m_edit_str[i], true))
            --i;

        if (i > 0)
            ++i;
    }

    m_cur_pos = i;
}

void line_edit_control::move_pos_right_word()
{
    const size_t edit_len = xr_strlen(m_edit_str);
    size_t i = m_cur_pos + 1;

    while (i < edit_len && !terminate_char(m_edit_str[i], true))
        ++i;

    //while (i < edit_len && terminate_char(m_edit_str[i]))
    //    ++i;

    while (i < edit_len && m_edit_str[i] == ' ')
        ++i;

    m_cur_pos = i;
}

void line_edit_control::compute_positions()
{
    m_p1 = m_cur_pos;
    m_p2 = m_cur_pos;

    if (m_unselected_mode)
        return;

    if (m_cur_pos > m_select_start)
        m_p1 = m_select_start;

    else if (m_cur_pos < m_select_start)
        m_p2 = m_select_start;
}

void line_edit_control::clamp_cur_pos() { clamp<size_t>(m_cur_pos, 0, xr_strlen(m_edit_str)); }
void line_edit_control::SwitchKL()
{
    cpcstr hint = SDL_GetHint(SDL_HINT_GRAB_KEYBOARD);
    // if SDL_HINT_GRAB_KEYBOARD is not set to 1 then return;
    if (!hint || 0 != xr_strcmp("1", hint))
        return; // System will handle it
#ifdef XR_PLATFORM_WINDOWS
    if (pInput->IsExclusiveMode())
        ActivateKeyboardLayout((HKL)HKL_NEXT, 0);
#endif
}
// -------------------------------------------------------------------------------------------------

void remove_spaces(pstr str)
{
    const size_t str_size = xr_strlen(str);
    if (str_size < 1)
    {
        return;
    }
    auto new_str = (pstr)xr_alloca((str_size + 1) * sizeof(char));
    new_str[0] = 0;

    size_t a = 0, b = 0, i = 0;
    while (b < str_size)
    {
        a = b;

        while (a < str_size && str[a] == ' ')
            ++a;

        b = a;

        while (b < str_size && str[b] != ' ')
            ++b;

        strncpy_s(new_str + i, str_size - i + 1, str + a, b - a);
        i += (b - a);

        if (i < str_size)
            new_str[i] = ' ';

        ++b;
        ++i;
    }
    --i;

    if (i < str_size)
        strncpy_s(str, str_size, new_str, i);
}

void split_cmd(pstr first, pstr second, pcstr str)
{
    first[0] = 0;
    second[0] = 0;

    const size_t str_size = xr_strlen(str);
    if (str_size < 1)
        return;

    // split into =>>(cmd) (params)
    size_t a = 0;

    while (a < str_size && str[a] != ' ')
        ++a;

    strncpy_s(first, str_size + 1, str, a);

    if (a < str_size)
        first[a] = 0;

    else
        first[str_size] = 0;

    ++a;
    if (a < str_size)
    {
        strncpy_s(second, str_size + 1, str + a, str_size - a);
        second[str_size - a] = 0;
    }
}

} // namespace text_editor
