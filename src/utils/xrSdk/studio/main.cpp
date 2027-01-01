// xrStudio: редактор модов. Запуск: xrStudio [папка игры | project.xrsdk]
// Для проверки без человека: --open ФАЙЛ, --level ИМЯ, --quad, --shade N, --shot КАРТИНКА.png -- показать, снять окно и выйти;
// --play ФАЙЛ -- перед этим нажать, что в нём написано (см. Script), --settings ФАЙЛ -- список проектов оттуда, а не настоящий.
#include "panels.h"

#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl2.h"

#include <algorithm>

#include <fstream>
#include <sstream>

using namespace xrsdk;

// Мышь и клавиши из файла, по строке на действие: click X Y, double X Y, right X Y, drag X Y X2 Y2, hold КЛАВИША, free КЛАВИША,
// key КЛАВИША, text СЛОВА, wheel N, move X Y, look DX DY (поворот головы в «Руках»), wait КАДРОВ, shot КАРТИНКА.png. Каждое ждёт, пока закончатся фоновые дела.
struct Script
{
    struct Step { std::string what; float x = 0, y = 0; int button = 0; bool down = false; ImGuiKey key = ImGuiKey_None; int wait = 0; };
    std::vector<Step> steps;
    size_t at = 0;
    int pause = 0;
    std::string shot;
    float look_x = 0, look_y = 0;

    explicit Script(const std::string& file)
    {
        std::ifstream in(utf8_path(file));
        const auto add = [&](const char* what, float x = 0, float y = 0, int button = 0, bool down = false) { steps.push_back({ what, x, y, button, down, ImGuiKey_None, 2 }); };
        for (std::string line; !file.empty() && std::getline(in, line);)
        {
            std::istringstream s(line);
            std::string verb, word;
            float x = 0, y = 0;
            s >> verb;
            if (verb.empty() || verb[0] == '#')
                continue;
            if (verb == "click" || verb == "double" || verb == "right" || verb == "drag" || verb == "move")
            {
                s >> x >> y;
                add("move", x, y);
                const int b = verb == "right";
                if (verb != "move")
                    add("button", 0, 0, b, true);
                if (verb == "drag")
                {
                    float x2 = x, y2 = y;
                    s >> x2 >> y2;
                    for (int i = 1; i <= 12; ++i)
                        add("move", x + (x2 - x) * float(i) / 12, y + (y2 - y) * float(i) / 12);
                }
                if (verb != "move")
                    add("button", 0, 0, b, false);
                if (verb == "double")
                    add("button", 0, 0, b, true), add("button", 0, 0, b, false);
            }
            else if (verb == "key" || verb == "hold" || verb == "free")
            {
                s >> word;
                for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; ++k)
                    if (word == ImGui::GetKeyName(ImGuiKey(k)))
                        for (const bool down : { true, false })
                            if (verb == "key" || (verb == "hold") == down)
                                steps.push_back({ "key", 0, 0, 0, down, ImGuiKey(k), 2 });
            }
            else if (verb == "wheel")
                s >> x, add("wheel", x);
            else if (verb == "look")
                s >> x >> y, add("look", x, y);
            else if (verb == "wait")
                s >> x, steps.push_back({ "wait", 0, 0, 0, false, ImGuiKey_None, int(x) });
            else
            {
                std::getline(s >> std::ws, word);
                steps.push_back({ verb + " " + word, 0, 0, 0, false, ImGuiKey_None, 3 });
            }
        }
    }
    bool done() const { return at >= steps.size() && !pause; }
    void step(ImGuiIO& io, bool ready)
    {
        if (pause > 0)
        {
            --pause;
            return;
        }
        if (at >= steps.size() || !ready)
            return;
        const Step& s = steps[at++];
        pause = s.wait;
        if (s.what == "look") look_x = s.x, look_y = s.y;
        else if (s.what == "move") io.AddMousePosEvent(s.x, s.y);
        else if (s.what == "button") io.AddMouseButtonEvent(s.button, s.down);
        else if (s.what == "wheel") io.AddMouseWheelEvent(0, s.x);
        else if (s.what == "key")
        {
            if (s.key == ImGuiKey_LeftCtrl) io.AddKeyEvent(ImGuiMod_Ctrl, s.down);
            if (s.key == ImGuiKey_LeftShift) io.AddKeyEvent(ImGuiMod_Shift, s.down);
            io.AddKeyEvent(s.key, s.down);
        }
        else if (s.what.rfind("text ", 0) == 0) io.AddInputCharactersUTF8(s.what.c_str() + 5);
        else if (s.what.rfind("shot ", 0) == 0) shot = s.what.substr(5);
    }
};

static bool capture(const std::string& to, int w, int h, std::string& error)
{
    bytes raw(size_t(w) * size_t(h) * 4), flipped(raw.size());
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, raw.data());
    for (int y = 0; y < h; ++y)
        std::memcpy(&flipped[size_t(y) * size_t(w) * 4], &raw[size_t(h - 1 - y) * size_t(w) * 4], size_t(w) * 4);
    for (size_t i = 3; i < flipped.size(); i += 4)
        flipped[i] = 255;
    return save_png(utf8_path(to), u32(w), u32(h), flipped, error);
}

int main(int argc, char** argv)
{
    std::string start, open, level, shot, play, settings;
    bool quad = false, build = false;
    int shade = 0;
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        const auto next = [&] { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
        if (a == "--open") open = next();
        else if (a == "--level") level = next();
        else if (a == "--shot") shot = next();
        else if (a == "--shade") shade = atoi(next().c_str());
        else if (a == "--quad") quad = true;
        else if (a == "--build") build = true;
        else if (a == "--play") play = next();
        else if (a == "--settings") settings = next();
        else start = a;
    }
    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_VIDEO))
    {
        fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_Window* window = SDL_CreateWindow("xrStudio", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1600, 920,
        SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | (shot.empty() ? 0 : SDL_WINDOW_HIDDEN));
    const SDL_GLContext context = window ? SDL_GL_CreateContext(window) : nullptr;
    if (!context || !gl::load())
    {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "xrStudio", "Нужна видеокарта с OpenGL 3.3", window);
        return 1;
    }
    SDL_GL_SetSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigWindowsMoveFromTitleBarOnly = true;
    char* pref = SDL_GetPrefPath("oxrm", "xrStudio");
    // Новая панель -- новый номер: в старой раскладке для неё нет места.
    static std::string ini = shot.empty() && pref ? std::string(pref) + "panels_2.ini" : std::string();
    io.IniFilename = ini.empty() ? nullptr : ini.c_str();
    load_fonts(17);
    theme(1);
    ImGui_ImplSDL2_InitForOpenGL(window, context);
    ImGui_ImplOpenGL3_Init("#version 330 core");

    int code = 0;
    {
        App app;
        Panels panels(app);
        std::string error;
        if (!app.viewer.init(error))
            app.log(error, 2);
        app.textures = std::make_unique<TextureCache>(app);
        app.settings = pref ? utf8_path(std::string(pref) + "settings.json") : fs::path("xrstudio.json");
        if (!shot.empty())
            app.settings = settings.empty() ? fs::temp_directory_path() / "xrstudio-shot.json" : utf8_path(settings);
        if (shot.empty() || !settings.empty())
            app.load_settings();
        Script script(play);
        panels.layout_reset = ini.empty() || !fs::exists(ini);
        panels.quad = quad;
        app.view.shade = Shade(std::clamp(shade, 0, 3));
        app.view.bones = quad;
        if (!start.empty())
        {
            panels.show_start = false;
            if (ends_with(start, ".xrsdk"))
                app.open_project(utf8_path(start));
            else
                app.open_game(utf8_path(start), {});
        }
        bool run = true, asked = false;
        int quiet = 0;
        std::string title;
        while (run)
        {
            SDL_Event e;
            // Когда ничего не происходит, не крутить видеокарту впустую.
            if (shot.empty() && !app.jobs.busy() && !app.textures->waiting() && !(SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS))
                SDL_WaitEventTimeout(nullptr, 200);
            const bool captured = panels.hands.captured();
            if (captured != (SDL_GetRelativeMouseMode() == SDL_TRUE) && shot.empty())
                SDL_SetRelativeMouseMode(captured ? SDL_TRUE : SDL_FALSE);
            io.ConfigFlags = captured ? io.ConfigFlags & ~ImGuiConfigFlags_NavEnableKeyboard : io.ConfigFlags | ImGuiConfigFlags_NavEnableKeyboard;
            while (SDL_PollEvent(&e))
            {
                if (captured && e.type == SDL_MOUSEMOTION)
                {
                    panels.hands.look(float(e.motion.xrel), float(e.motion.yrel));
                    continue;
                }
                ImGui_ImplSDL2_ProcessEvent(&e);
                if (e.type == SDL_QUIT || (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_CLOSE && e.window.windowID == SDL_GetWindowID(window)))
                    panels.ask_quit();
                if (e.type == SDL_DROPFILE && e.drop.file)
                {
                    const std::string p = e.drop.file;
                    SDL_free(e.drop.file);
                    if (ends_with(p, ".xrsdk") || fs::is_directory(utf8_path(p)))
                        panels.open_path(p);
                    else
                        panels.offer_import({ p });
                }
            }
            app.jobs.poll();
            app.textures->poll();
            if (!asked && (app.vfs || start.empty()) && !app.jobs.busy())
            {
                asked = true;
                if (!open.empty())
                    app.open_file(game_path(open));
                if (!level.empty())
                    app.open_level("levels\\" + level);
                if (build)
                    app.build(Target::pc), app.build(Target::android);
            }
            const std::string want = "xrStudio" + (app.project.name.empty() ? std::string() : " - " + app.project.name);
            if (want != title)
                SDL_SetWindowTitle(window, (title = want).c_str());
            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplSDL2_NewFrame();
            if (captured)
                io.AddMousePosEvent(panels.view_centre[0], panels.view_centre[1]);
            panels.hands.look(script.look_x, script.look_y);
            script.look_x = script.look_y = 0;
            script.step(io, asked && !app.jobs.busy() && !app.textures->waiting());
            ImGui::NewFrame();
            panels.draw();
            run = run && !panels.quit;
            ImGui::Render();
            int w, h;
            SDL_GL_GetDrawableSize(window, &w, &h);
            glViewport(0, 0, w, h);
            glClearColor(0.125f, 0.133f, 0.145f, 1);
            glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            if (!script.shot.empty())
            {
                if (!capture(script.shot, w, h, error))
                    fprintf(stderr, "%s\n", error.c_str()), code = 1;
                script.shot.clear();
            }
            if (!shot.empty())
            {
                quiet = script.done() && asked && !app.jobs.busy() && !app.textures->waiting() ? quiet + 1 : 0;
                if (quiet == 10 || SDL_GetTicks() > 60000)
                {
                    if (!capture(shot, w, h, error))
                        fprintf(stderr, "%s\n", error.c_str()), code = 1;
                    for (const LogLine& l : app.lines)
                    {
                        printf("%s%s\n", l.level == 2 ? "ОШИБКА " : l.level ? "! " : "", l.text.c_str());
                        code = l.level == 2 ? 1 : code;
                    }
                    run = false;
                }
            }
            SDL_GL_SwapWindow(window);
        }
        app.textures.reset();
    }
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    SDL_free(pref);
    SDL_GL_DeleteContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return code;
}
