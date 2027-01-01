// Проверка dp8 без игры: сервер и клиент в одном процессе, петля 127.0.0.1.
#include "dp8.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <random>
#include <thread>
#include <functional>

namespace dp8
{
extern int test_loss;
extern std::atomic<bool> test_outage;
}

using namespace dp8;

static int failures = 0;
#define CHECK(x)                                                                 \
    do                                                                           \
    {                                                                            \
        if (!(x))                                                                \
        {                                                                        \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);             \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

static std::vector<std::uint8_t> make_msg(std::uint32_t index, std::uint32_t size)
{
    std::vector<std::uint8_t> v(size < 8 ? 8 : size);
    std::memcpy(v.data(), &index, 4);
    std::uint32_t sz = std::uint32_t(v.size());
    std::memcpy(v.data() + 4, &sz, 4);
    for (size_t i = 8; i < v.size(); ++i)
        v[i] = std::uint8_t(index * 31 + i);
    return v;
}

static bool check_msg(const std::uint8_t* p, std::uint32_t n, std::uint32_t expected)
{
    if (n < 8)
        return false;
    std::uint32_t index, sz;
    std::memcpy(&index, p, 4);
    std::memcpy(&sz, p + 4, 4);
    if (index != expected || sz != n)
        return false;
    for (size_t i = 8; i < n; ++i)
        if (p[i] != std::uint8_t(index * 31 + i))
            return false;
    return true;
}

struct sv_handler : server_handler
{
    std::mutex m;
    std::uint32_t player = 0;
    std::u16string name;
    std::vector<std::uint8_t> data;
    std::atomic<std::uint32_t> next{ 0 };
    std::atomic<int> bad{ 0 };
    std::atomic<int> destroyed{ 0 };
    std::atomic<int> enums{ 0 };
    bool reject = false;

    bool dp_enum_query(const address&, const std::uint8_t* d, std::uint32_t n) override
    {
        ++enums;
        return n == 10 && !std::strcmp((const char*)d, "ToConnect");
    }
    bool dp_indicate_connect(const address&, std::string& reply) override
    {
        if (reject)
            reply = "banned";
        return !reject;
    }
    void dp_create_player(std::uint32_t dpnid, const std::u16string& n, const std::uint8_t* d, std::uint32_t s) override
    {
        std::lock_guard<std::mutex> g(m);
        player = dpnid;
        name = n;
        data.assign(d, d + s);
    }
    void dp_destroy_player(std::uint32_t) override { ++destroyed; }
    void dp_receive(std::uint32_t, const std::uint8_t* d, std::uint32_t n) override
    {
        if (!check_msg(d, n, next))
            ++bad;
        ++next;
    }
};

struct cl_handler : client_handler
{
    std::atomic<std::uint32_t> next{ 0 };
    std::atomic<int> bad{ 0 };
    std::atomic<int> terminated{ 0 };
    std::string reason;

    void dp_receive(const std::uint8_t* d, std::uint32_t n) override
    {
        if (!check_msg(d, n, next))
            ++bad;
        ++next;
    }
    void dp_terminate(hresult, const std::uint8_t* d, std::uint32_t n) override
    {
        reason.assign((const char*)d, n);
        ++terminated;
    }
};

static bool wait_for(const std::function<bool()>& f, int ms)
{
    for (int i = 0; i < ms / 5; ++i)
    {
        if (f())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return f();
}

static void run(int loss, bool password_test)
{
    std::printf("== loss %d%%%s\n", loss, password_test ? " (пароль)" : "");
    test_loss = 0;
    guid app = guid::random();
    app_desc d;
    d.flags = SESSION_CLIENT_SERVER | SESSION_NODPNSVR;
    d.max_players = 4;
    d.session_name = u"Тест/сессия";
    d.application = app;
    d.app_reserved.assign(768, 0x5A);
    if (password_test)
    {
        d.flags |= SESSION_REQUIREPASSWORD;
        d.password = u"secret";
    }

    sv_handler sh;
    server sv;
    CHECK(sv.host(d, 25446, &sh) == OK);

    client cl;
    CHECK(cl.bind(25447) == OK);
    address to;
    CHECK(resolve("localhost", 25446, to));
    std::vector<enum_result> hosts;
    const char enum_data[] = "ToConnect";
    CHECK(cl.enum_hosts(to, app, enum_data, sizeof(enum_data), 10, 300, hosts) == OK);
    CHECK(hosts.size() == 1);
    if (!hosts.empty())
    {
        CHECK(hosts[0].desc.session_name == d.session_name);
        CHECK(hosts[0].desc.app_reserved == d.app_reserved);
        CHECK(hosts[0].desc.current_players == 1);
        CHECK(hosts[0].from.port == 25446);
    }

    test_loss = loss;
    cl_handler ch;
    app_desc want;
    want.application = app;
    if (!hosts.empty())
        want.instance = hosts[0].desc.instance;
    if (password_test)
    {
        want.password = u"wrong";
        app_desc s;
        std::string reply;
        client bad;
        CHECK(bad.bind(25448) == OK);
        CHECK(bad.connect(to, want, u"Bad", "x", 1, &ch, s, reply) == ERR_INVALIDPASSWORD);
        bad.close();
        want.password = u"secret";
    }
    std::uint8_t player[136];
    for (int i = 0; i < 136; ++i)
        player[i] = std::uint8_t(i);
    app_desc session;
    std::string reply;
    const hresult hr = cl.connect(to, want, u"Игрок", player, sizeof(player), &ch, session, reply);
    CHECK(hr == OK);
    CHECK(session.app_reserved == d.app_reserved);
    CHECK(session.session_name == d.session_name);
    CHECK(wait_for([&] { std::lock_guard<std::mutex> g(sh.m); return sh.player != 0; }, 3000));
    {
        std::lock_guard<std::mutex> g(sh.m);
        CHECK(sh.name == u"Игрок");
        CHECK(sh.data.size() == 136 && std::memcmp(sh.data.data(), player, 136) == 0);
    }

    std::mt19937 r(1234);
    const std::uint32_t count = 1500;
    auto t0 = std::chrono::steady_clock::now();
    std::atomic<bool> mon_run{ true };
    std::thread mon([&] {
        while (mon_run)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(2000));
            link_stats cs{}, ss{};
            cl.stats(cs);
            std::uint32_t id;
            { std::lock_guard<std::mutex> g(sh.m); id = sh.player; }
            sv.stats(id, ss);
            std::printf("   ... sv.next %u cl.next %u clq %u svq %u clretry %u svretry %u\n", sh.next.load(), ch.next.load(),
                cl.send_queue(), sv.send_queue(id), cs.retried, ss.retried);
            std::fflush(stdout);
        }
    });
    std::thread a([&] {
        for (std::uint32_t i = 0; i < count; ++i)
        {
            const std::uint32_t size = (i % 50 == 0) ? 20000 + i : 8 + (i * 37) % 900;
            auto msg = make_msg(i, size);
            while (cl.send_queue() > 64)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            CHECK(cl.send(msg.data(), std::uint32_t(msg.size()), 8) == OK);
        }
    });
    std::thread b([&] {
        std::uint32_t id;
        {
            std::lock_guard<std::mutex> g(sh.m);
            id = sh.player;
        }
        for (std::uint32_t i = 0; i < count; ++i)
        {
            const std::uint32_t size = (i % 70 == 0) ? 30000 : 8 + (i * 13) % 1500;
            auto msg = make_msg(i, size);
            while (sv.send_queue(id) > 64)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            CHECK(sv.send_to(id, msg.data(), std::uint32_t(msg.size()), 8) == OK);
        }
    });
    a.join();
    b.join();
    CHECK(wait_for([&] { return sh.next == count && ch.next == count; }, 60000));
    mon_run = false;
    mon.join();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    std::printf("   доставлено: сервер %u, клиент %u, ошибок %d/%d, %lld мс\n", sh.next.load(), ch.next.load(),
        sh.bad.load(), ch.bad.load(), (long long)ms);
    CHECK(sh.bad == 0 && ch.bad == 0);
    link_stats st;
    if (cl.stats(st))
        std::printf("   rtt %u мс, повторов клиента %u\n", st.rtt_ms, st.retried);

    // выгнать игрока
    std::uint32_t id;
    {
        std::lock_guard<std::mutex> g(sh.m);
        id = sh.player;
    }
    const char why[] = "st_kicked_by_server";
    CHECK(sv.destroy_client(id, why, sizeof(why)) == OK);
    CHECK(wait_for([&] { return ch.terminated == 1; }, 10000));
    CHECK(ch.reason == std::string(why, sizeof(why)));
    CHECK(wait_for([&] { return sh.destroyed == 1; }, 10000));
    test_loss = 0;
    cl.close();
    sv.close();
}

static void run_reject()
{
    std::printf("== отказ игрой\n");
    test_loss = 0;
    app_desc d;
    d.flags = SESSION_CLIENT_SERVER;
    d.application = guid::random();
    d.session_name = u"x";
    sv_handler sh;
    sh.reject = true;
    server sv;
    CHECK(sv.host(d, 25446, &sh) == OK);
    client cl;
    CHECK(cl.bind(25447) == OK);
    address to;
    resolve("127.0.0.1", 25446, to);
    cl_handler ch;
    app_desc want;
    want.application = d.application;
    app_desc s;
    std::string reply;
    CHECK(cl.connect(to, want, u"a", nullptr, 0, &ch, s, reply) == ERR_HOSTREJECTEDCONNECTION);
    CHECK(reply == std::string("banned", 7));
    // Нет сервера: должен вернуться с ошибкой, а не зависнуть.
    client lone;
    CHECK(lone.bind(25449) == OK);
    address nowhere;
    resolve("127.0.0.1", 25999, nowhere);
    std::vector<enum_result> hosts;
    CHECK(lone.enum_hosts(nowhere, d.application, "ToConnect", 10, 3, 200, hosts) == OK);
    CHECK(hosts.empty());
    cl.close();
    sv.close();
}

// Пропуск связи: соединение живёт, после возврата всё доходит. seconds -- сколько связи нет.
static void run_outage(int seconds)
{
    std::printf("== связи нет %d с\n", seconds);
    test_loss = 0;
    app_desc d;
    d.flags = SESSION_CLIENT_SERVER;
    d.application = guid::random();
    d.session_name = u"x";
    d.max_players = 4;
    sv_handler sh;
    server sv;
    CHECK(sv.host(d, 25446, &sh) == OK);
    client cl;
    CHECK(cl.bind(25447) == OK);
    address to;
    resolve("127.0.0.1", 25446, to);
    cl_handler ch;
    app_desc want;
    want.application = d.application;
    app_desc s;
    std::string reply;
    CHECK(cl.connect(to, want, u"a", "x", 1, &ch, s, reply) == OK);
    CHECK(wait_for([&] { std::lock_guard<std::mutex> g(sh.m); return sh.player != 0; }, 3000));
    std::uint32_t id;
    {
        std::lock_guard<std::mutex> g(sh.m);
        id = sh.player;
    }
    const auto start = std::chrono::steady_clock::now();
    const auto passed = [&] { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count(); };
    std::uint32_t sent = 0;
    while (passed() < 1000 + seconds * 1000)
    {
        test_outage = passed() > 500 && passed() < 500 + seconds * 1000;
        const auto msg = make_msg(sent, 200);
        cl.send(msg.data(), 200, 8);
        sv.send_to(id, msg.data(), 200, 8);
        ++sent;
        std::this_thread::sleep_for(std::chrono::milliseconds(33));
    }
    test_outage = false;
    const bool all = wait_for([&] { return sh.next == sent && ch.next == sent; }, 8000);
    std::printf("   отправлено %u, дошло %u и %u, догнало за %lld мс после возврата, разрывов %d\n", sent, sh.next.load(), ch.next.load(),
        (long long)(passed() - 500 - seconds * 1000), ch.terminated.load() + sh.destroyed.load());
    CHECK(all && !ch.terminated && !sh.destroyed && !sh.bad && !ch.bad);
    cl.close();
    sv.close();
}

int main(int argc, char** argv)
{
    if (argc > 1)
    {
        run_outage(std::atoi(argv[1]));
        return failures ? 1 : 0;
    }
    run(0, false);
    run(10, false);
    run(25, true);
    run_reject();
    std::printf(failures ? "ИТОГ: %d ошибок\n" : "ИТОГ: всё верно\n", failures);
    return failures ? 1 : 0;
}
