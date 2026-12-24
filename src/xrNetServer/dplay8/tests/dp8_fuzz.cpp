// Порча входящих датаграмм dp8 под ASan/UBSan: сервер и клиент в одном процессе, часть пакетов портится,
// отдельный поток шлёт на порт сервера случайный мусор. Цель -- ни падений, ни ошибок санитайзеров, ни зависаний.
#include "dp8.h"

#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <random>
#include <thread>

namespace dp8
{
extern int test_loss;
extern int test_fuzz;
} // namespace dp8

using namespace dp8;

struct sv_h : server_handler
{
    std::atomic<int> got{ 0 };
    std::uint32_t player = 0;
    std::mutex m;
    bool dp_enum_query(const address&, const std::uint8_t*, std::uint32_t) override { return true; }
    bool dp_indicate_connect(const address&, std::string&) override { return true; }
    void dp_create_player(std::uint32_t id, const std::u16string&, const std::uint8_t*, std::uint32_t) override
    {
        std::lock_guard<std::mutex> g(m);
        player = id;
    }
    void dp_destroy_player(std::uint32_t) override {}
    void dp_receive(std::uint32_t, const std::uint8_t*, std::uint32_t) override { ++got; }
};

struct cl_h : client_handler
{
    std::atomic<int> got{ 0 };
    void dp_receive(const std::uint8_t*, std::uint32_t) override { ++got; }
    void dp_terminate(hresult, const std::uint8_t*, std::uint32_t) override {}
};

int main(int argc, char** argv)
{
    const int seconds = argc > 1 ? std::atoi(argv[1]) : 30;
    const unsigned seed = argc > 2 ? unsigned(std::atoi(argv[2])) : 1;
    std::mt19937 rnd(seed);
    guid app = guid::random();
    app_desc d;
    d.flags = SESSION_CLIENT_SERVER | SESSION_NODPNSVR;
    d.max_players = 4;
    d.session_name = u"fuzz";
    d.application = app;
    d.app_reserved.assign(300, 0x5A);

    sv_h sh;
    server sv;
    if (sv.host(d, 25546, &sh) != OK)
    {
        std::printf("не удалось поднять сервер\n");
        return 2;
    }

    // Поток мусора прямо на порт сервера.
    std::atomic<bool> run{ true };
    std::thread junk([&] {
        int fd = socket(AF_INET, SOCK_DGRAM, 0);
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons(25546);
        to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        std::mt19937 r(seed * 7 + 1);
        std::uint8_t buf[1500];
        while (run)
        {
            const size_t n = 1 + r() % 1400;
            for (size_t i = 0; i < n; ++i)
                buf[i] = std::uint8_t(r());
            if (r() % 2)
                buf[0] = std::uint8_t(r() % 3); // нулевой байт -- поиск, 0xFF и т. п. -- служебные кадры
            sendto(fd, buf, n, 0, reinterpret_cast<sockaddr*>(&to), sizeof(to));
            if (r() % 50 == 0)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        close(fd);
    });

    test_fuzz = argc > 3 ? std::atoi(argv[3]) : 25;
    auto t_end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    int sessions = 0, connected = 0;
    while (std::chrono::steady_clock::now() < t_end)
    {
        client cl;
        if (cl.bind(25547) != OK)
            break;
        address to;
        resolve("127.0.0.1", 25546, to);
        std::vector<enum_result> hosts;
        cl.enum_hosts(to, app, "ToConnect", 10, 2, 100, hosts);
        cl_h ch;
        app_desc want;
        want.application = app;
        app_desc session;
        std::string reply;
        std::uint8_t player[136];
        for (auto& b : player)
            b = std::uint8_t(rnd());
        ++sessions;
        if (cl.connect(to, want, u"fuzz", player, sizeof(player), &ch, session, reply) == OK)
        {
            ++connected;
            for (int i = 0; i < 300 && std::chrono::steady_clock::now() < t_end; ++i)
            {
                std::uint8_t msg[3000];
                const size_t n = 1 + rnd() % 3000;
                for (size_t k = 0; k < n; ++k)
                    msg[k] = std::uint8_t(rnd());
                cl.send(msg, std::uint32_t(n), 8);
                std::uint32_t id;
                {
                    std::lock_guard<std::mutex> g(sh.m);
                    id = sh.player;
                }
                if (id)
                    sv.send_to(id, msg, std::uint32_t(n), 8);
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        }
        cl.close();
    }
    run = false;
    junk.join();
    test_fuzz = 0;
    sv.close();
    std::printf("fuzz: сеансов %d, подключилось %d, принято сервером %d -- без падений\n", sessions, connected,
        sh.got.load());
    return 0;
}
