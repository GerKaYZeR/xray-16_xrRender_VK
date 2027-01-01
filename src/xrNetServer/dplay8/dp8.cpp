#if !defined(DP8_STANDALONE)
#include "stdafx.h"
#endif

#include "dp8.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <random>
#include <thread>

#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace dp8
{
#if defined(DP8_STANDALONE)
int test_loss = 0; // проверка: процент теряемых входящих датаграмм
std::atomic<bool> test_outage{ false }; // проверка: связи нет совсем
int test_fuzz = 0; // проверка: процент входящих датаграмм, которые портятся случайно (dp8_fuzz)
#endif

namespace
{
using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

void dp_log(const char* format, ...)
{
    char text[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(text, sizeof(text), format, args);
    va_end(args);
#if defined(DP8_STANDALONE)
    std::printf("%s\n", text);
    std::fflush(stdout);
#else
    Msg("%s", text);
#endif
}

// Трассировка кадров после появления «дыры» в принятых (7.11): сколько ещё кадров записать в журнал.
static int g_dp_trace = 0;

u64 now_ms()
{
    using namespace std::chrono;
    return u64(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

// One generator per thread: each dp8 instance has its own worker thread, and the
// game thread enumerates hosts and connects. A single shared std::mt19937 was a
// data race (UBSan in dp8_fuzz: index 624 out of bounds inside mt19937).
std::mt19937& rng()
{
    thread_local std::mt19937 generator{ std::random_device{}() };
    return generator;
}

// ---------------------------------------------------------------- разбор и сборка, всё little-endian

struct writer
{
    std::vector<u8> b;

    void w8(u8 v) { b.push_back(v); }
    void w16(u16 v)
    {
        w8(u8(v));
        w8(u8(v >> 8));
    }
    void w32(u32 v)
    {
        w16(u16(v));
        w16(u16(v >> 16));
    }
    void bytes(const void* data, size_t size)
    {
        const u8* p = static_cast<const u8*>(data);
        b.insert(b.end(), p, p + size);
    }
    void wguid(const guid& g) { bytes(g.data, sizeof(g.data)); }
    void wstr(const std::u16string& s) // UTF-16 с нулём
    {
        for (char16_t c : s)
            w16(u16(c));
        w16(0);
    }
    void put32(size_t at, u32 v)
    {
        for (int i = 0; i < 4; ++i)
            b[at + i] = u8(v >> (8 * i));
    }
    size_t size() const { return b.size(); }
};

struct reader
{
    const u8* p;
    size_t n;
    size_t off{};
    bool ok{ true };

    reader(const u8* data, size_t size) : p(data), n(size) {}

    size_t left() const { return off <= n ? n - off : 0; }
    bool need(size_t count)
    {
        if (left() < count)
            ok = false;
        return ok;
    }
    u8 r8() { return need(1) ? p[off++] : 0; }
    u16 r16()
    {
        const u16 lo = r8();
        return u16(lo | (u16(r8()) << 8));
    }
    u32 r32()
    {
        const u32 lo = r16();
        return lo | (u32(r16()) << 16);
    }
    void rguid(guid& g)
    {
        if (need(16))
        {
            std::memcpy(g.data, p + off, 16);
            off += 16;
        }
    }
    void skip(size_t count)
    {
        if (need(count))
            off += count;
    }
};

u32 get32(const u8* p) { return u32(p[0]) | (u32(p[1]) << 8) | (u32(p[2]) << 16) | (u32(p[3]) << 24); }

// Поле «смещение + размер» внутри сообщения; base -- начало отсчёта.
bool field(const u8* base, size_t size, u32 offset, u32 length, const u8*& out)
{
    out = nullptr;
    if (!offset || !length)
        return true;
    if (u64(offset) + length > size)
        return false;
    out = base + offset;
    return true;
}

std::u16string wide(const u8* p, u32 bytes)
{
    std::u16string s;
    for (u32 i = 0; i + 1 < bytes; i += 2)
    {
        const char16_t c = char16_t(p[i] | (p[i + 1] << 8));
        if (!c)
            break;
        s.push_back(c);
    }
    return s;
}

// ---------------------------------------------------------------- константы протокола

// DFRAME bCommand
constexpr u8 CMD_DATA = 0x01;
constexpr u8 CMD_RELIABLE = 0x02;
constexpr u8 CMD_SEQUENTIAL = 0x04;
constexpr u8 CMD_POLL = 0x08;
constexpr u8 CMD_NEW_MSG = 0x10;
constexpr u8 CMD_END_MSG = 0x20;
constexpr u8 CMD_USER_1 = 0x40;
constexpr u8 CMD_USER_2 = 0x80;
// DFRAME bControl
constexpr u8 CTL_RETRY = 0x01;
constexpr u8 CTL_KEEPALIVE = 0x02;
constexpr u8 CTL_COALESCE = 0x04;
constexpr u8 CTL_END_STREAM = 0x08;
constexpr u8 CTL_SACK1 = 0x10;
constexpr u8 CTL_SACK2 = 0x20;
constexpr u8 CTL_SEND1 = 0x40;
constexpr u8 CTL_SEND2 = 0x80;
// CFRAME
constexpr u8 CFRAME = 0x80;
constexpr u8 CF_POLL = 0x08;
constexpr u8 OP_CONNECT = 0x01;
constexpr u8 OP_CONNECTED = 0x02;
constexpr u8 OP_CONNECTED_SIGNED = 0x03;
constexpr u8 OP_HARD_DISCONNECT = 0x04;
constexpr u8 OP_SACK = 0x06;
constexpr u8 SACK_RESPONSE = 0x01;
constexpr u8 SACK_SACK1 = 0x02;
constexpr u8 SACK_SACK2 = 0x04;
constexpr u8 SACK_SEND1 = 0x08;
constexpr u8 SACK_SEND2 = 0x10;
// Поиск
constexpr u8 ENUM_QUERY = 0x02;
constexpr u8 ENUM_RESPONSE = 0x03;
// Ядро
constexpr u32 DN_CONNECT_INFO = 0xC1;
constexpr u32 DN_SEND_CONNECT_INFO = 0xC2;
constexpr u32 DN_ACK_CONNECT_INFO = 0xC3;
constexpr u32 DN_CONNECT_FAILED = 0xC5;
constexpr u32 DN_DESTROY_PLAYER = 0xD1;
constexpr u32 DN_TERMINATE_SESSION = 0xDF;

constexpr u32 PROTOCOL_VERSION = 0x00010006; // как у DirectX 9: коалесценция, keep-alive с сессией
constexpr u32 DNET_VERSION = 8; // DirectX 9
constexpr u32 NT_FLAG_HOST = 0x0002;
constexpr u32 NT_FLAG_CLIENT = 0x0200;
constexpr u32 NT_FLAG_SERVER = 0x0400;
constexpr u32 PLAYER_CLIENT = 0x0002; // dwFlags CONNECT_INFO: клиент

constexpr size_t MAX_PAYLOAD = 1360; // меньше MTU с заголовком и масками
constexpr u32 WINDOW = 32; // кадров в полёте
constexpr u32 LOST_AFTER = 25000; // столько кадр повторяется без ответа, потом связь считается потерянной
constexpr u32 MAX_RTO = 1000;     // реже не повторять: иначе после возврата связи игра стоит ещё до 5 секунд
constexpr u32 CONNECT_TIMEOUT = 10000;
constexpr u32 KEEPALIVE_IDLE = 10000;
constexpr u32 HOLE_TIMEOUT = 600;
constexpr u32 CLOSE_TIMEOUT = 3000;
// Пределы против чужих пакетов (любой может слать нам UDP): собранное из частей
// сообщение, число соединений, ответов поиска, размер имени и данных игрока.
constexpr size_t MAX_MESSAGE = 512 * 1024;
constexpr size_t MAX_CONNECTIONS = 96;
constexpr size_t MAX_HALF_OPEN = 32;
constexpr size_t MAX_ENUM_RESULTS = 256;
constexpr size_t MAX_PLAYER_DATA = 4096;
constexpr u32 MAX_NAME_BYTES = 256;
} // namespace

// ---------------------------------------------------------------- guid, адрес

bool guid::empty() const
{
    for (u8 v : data)
        if (v)
            return false;
    return true;
}

bool guid::operator==(const guid& other) const { return std::memcmp(data, other.data, 16) == 0; }
std::uint32_t guid::first32() const { return get32(data); }

guid guid::random()
{
    guid g;
    for (u8& v : g.data)
        v = u8(rng()());
    g.data[7] = u8((g.data[7] & 0x0F) | 0x40); // версия 4
    g.data[8] = u8((g.data[8] & 0x3F) | 0x80);
    return g;
}

std::string address::to_string() const
{
    char text[32];
    std::snprintf(text, sizeof(text), "%u.%u.%u.%u:%u", (ip >> 24) & 255, (ip >> 16) & 255, (ip >> 8) & 255,
        ip & 255, port);
    return text;
}

bool resolve(const char* host, std::uint16_t port, address& out)
{
    if (!host || !*host)
        return false;
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* list = nullptr;
    if (getaddrinfo(host, nullptr, &hints, &list) != 0 || !list)
        return false;
    out.ip = ntohl(reinterpret_cast<sockaddr_in*>(list->ai_addr)->sin_addr.s_addr);
    out.port = port;
    freeaddrinfo(list);
    return true;
}

// ---------------------------------------------------------------- соединение

namespace
{
struct tx_frame
{
    u8 seq{};
    u8 cmd{};
    u8 ctl{};
    bool last_of_message{};
    std::vector<u8> data;
    u64 first_sent{};
    u64 next_retry{};
    u32 retries{};
    bool sacked{};
};

struct rx_slot
{
    bool present{};
    bool lost{};
    u8 cmd{};
    u8 ctl{};
    std::vector<u8> data;
};

enum class link
{
    connecting, // мы шлём CONNECT
    accepting, // нам пришёл CONNECT, шлём CONNECTED
    open,
    closing, // END_STREAM отправлен
    dead,
};

enum class core
{
    none,
    wait_info, // сервер: ждём CONNECT_INFO
    indicating, // сервер: спрашиваем игру, пускать ли
    wait_ack, // сервер: SEND_CONNECT_INFO ушёл
    wait_reply, // клиент: CONNECT_INFO ушёл
    playing,
    failed,
};

struct connection
{
    address addr;
    link st{ link::connecting };
    u32 sess{};
    u32 peer_version{};
    u8 msg_id{};
    u8 peer_msg_id{};
    u64 cf_next{};
    u32 cf_interval{ 200 };
    u64 started{};

    // отправка
    u8 next_send{};
    std::deque<tx_frame> inflight;
    std::deque<tx_frame> waiting;
    u32 waiting_msgs{};
    u64 last_sent{};

    // приём
    u8 next_recv{};
    rx_slot rx[256];
    bool assembling{};
    bool asm_bad{};
    u8 asm_cmd{};
    std::vector<u8> asm_buf;
    bool ack_now{};
    bool ack_retry{};
    u64 ack_due{};
    u64 last_recv{};
    u8 peer_nseq{};      // следующий номер отправителя по его последнему кадру
    u64 hole_since{};    // с какого момента впереди next_recv есть недошедшие кадры
    bool peer_unreliable{}; // собеседник шлёт и ненадёжные кадры (настоящий DirectPlay): их он не повторяет

    u32 srtt{ 100 };
    bool rtt_valid{};

    bool end_recv{};
    u64 close_deadline{};

    core cs{ core::none };
    u32 dpnid{};
    u32 dnet_version{};
    std::u16string name;
    std::vector<u8> player_data;
    bool terminated{}; // клиент: сервер уже прислал TERMINATE_SESSION

    link_stats stats;
};

struct event
{
    enum kind
    {
        receive,
        create,
        destroy,
        terminate,
        indicate,
    } type;
    explicit event(kind k) : type(k) {}
    u32 dpnid{};
    address addr;
    hresult hr{};
    std::u16string name;
    std::vector<u8> data;
};
} // namespace

class endpoint
{
public:
    bool is_server{};
    int fd{ -1 };
    u16 port{};
    std::thread worker;
    std::atomic<bool> running{ false };

    mutable std::mutex lock;

    // Ограничение запросов по адресу отправителя: ведро на источник. Ответ на поиск и принятие соединения --
    // работа сервера за чужой счёт, и с поддельных адресов ею можно занять сервер или слать ответы жертве.
    struct source_rate
    {
        double tokens = 0;
        u64 last = 0;
    };
    std::unordered_map<std::uint32_t, source_rate> source_rates;
    bool source_allowed(std::uint32_t ip, double per_second, double burst)
    {
        const u64 now = now_ms();
        if (source_rates.size() > 4096)
        {
            for (auto it = source_rates.begin(); it != source_rates.end();)
                it = now - it->second.last > 10000 ? source_rates.erase(it) : std::next(it);
            if (source_rates.size() > 4096)
                source_rates.clear();
        }
        auto it = source_rates.find(ip);
        if (it == source_rates.end())
            it = source_rates.emplace(ip, source_rate{ burst, now }).first;
        source_rate& r = it->second;
        r.tokens = std::min(burst, r.tokens + double(now - r.last) * per_second / 1000.0);
        r.last = now;
        if (r.tokens < 1.0)
            return false;
        r.tokens -= 1.0;
        return true;
    }
    std::condition_variable cv;
    std::vector<std::unique_ptr<connection>> conns;
    std::vector<event> events;

    // сервер
    server_handler* sv{};
    app_desc desc;
    std::u16string server_name{ u"XRay Server" };
    u32 nt_version{ 2 }; // 1 -- группа всех игроков, 2 -- сервер
    u32 nt_index{ 2 };
    u32 server_dpnid{};

    // клиент
    client_handler* cl{};
    connection* server_conn{};
    hresult connect_hr{ 1 }; // 1 -- ещё ждём
    app_desc session;
    std::string reply;
    std::vector<enum_result> found;
    u16 enum_payload{};

    ~endpoint() { stop(); }

    // ------------------------------------------------------------ сокет и поток

    bool open_socket(u16 local_port)
    {
        fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0)
            return false;
        int size = 1 << 20;
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &size, sizeof(size));
        setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size));
        sockaddr_in sa{};
        sa.sin_family = AF_INET;
        sa.sin_addr.s_addr = htonl(INADDR_ANY);
        sa.sin_port = htons(local_port);
        if (::bind(fd, reinterpret_cast<sockaddr*>(&sa), sizeof(sa)) != 0)
        {
            ::close(fd);
            fd = -1;
            return false;
        }
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
        port = local_port;
        running = true;
        worker = std::thread([this] { run(); });
        return true;
    }

    void stop()
    {
        running = false;
        if (worker.joinable())
            worker.join();
        if (fd >= 0)
            ::close(fd);
        fd = -1;
    }

    void raw_send(const address& to, const u8* data, size_t size)
    {
        sockaddr_in sa{};
        sa.sin_family = AF_INET;
        sa.sin_addr.s_addr = htonl(to.ip);
        sa.sin_port = htons(to.port);
        sendto(fd, data, size, 0, reinterpret_cast<sockaddr*>(&sa), sizeof(sa));
    }

    void run()
    {
        std::vector<u8> buffer(65536);
        while (running)
        {
            pollfd p{ fd, POLLIN, 0 };
            poll(&p, 1, 5);
            for (;;)
            {
                sockaddr_in sa{};
                socklen_t len = sizeof(sa);
                const ssize_t n =
                    recvfrom(fd, buffer.data(), buffer.size(), 0, reinterpret_cast<sockaddr*>(&sa), &len);
                if (n <= 0)
                    break;
                address from;
                from.ip = ntohl(sa.sin_addr.s_addr);
                from.port = ntohs(sa.sin_port);
                datagram(from, buffer.data(), size_t(n));
            }
            {
                std::lock_guard<std::mutex> guard(lock);
                timers(now_ms());
            }
            dispatch();
        }
    }

    // ------------------------------------------------------------ события наверх -- без замка

    void dispatch()
    {
        std::vector<event> list;
        server_handler* sv_now;
        client_handler* cl_now;
        {
            std::lock_guard<std::mutex> guard(lock);
            list.swap(events);
            sv_now = sv;
            cl_now = cl;
        }
        server_handler* const sv = sv_now;
        client_handler* const cl = cl_now;
        for (event& e : list)
        {
            switch (e.type)
            {
            case event::receive:
                if (is_server && sv)
                    sv->dp_receive(e.dpnid, e.data.data(), u32(e.data.size()));
                else if (!is_server && cl)
                    cl->dp_receive(e.data.data(), u32(e.data.size()));
                break;
            case event::create:
                if (sv)
                    sv->dp_create_player(e.dpnid, e.name, e.data.data(), u32(e.data.size()));
                break;
            case event::destroy:
                if (sv)
                    sv->dp_destroy_player(e.dpnid);
                break;
            case event::terminate:
                if (cl)
                    cl->dp_terminate(e.hr, e.data.data(), u32(e.data.size()));
                break;
            case event::indicate:
            {
                std::string text;
                const bool accept = !sv || sv->dp_indicate_connect(e.addr, text);
                std::lock_guard<std::mutex> guard(lock);
                connection* c = find(e.addr);
                if (c && c->cs == core::indicating)
                    finish_accept(*c, accept, text);
                break;
            }
            }
        }
    }

    connection* find(const address& a)
    {
        for (auto& c : conns)
            if (c->addr == a && c->st != link::dead)
                return c.get();
        return nullptr;
    }

    connection* find_dpnid(u32 dpnid) const
    {
        for (auto& c : conns)
            if (c->dpnid == dpnid && c->cs == core::playing && c->st != link::dead)
                return c.get();
        return nullptr;
    }

    // ------------------------------------------------------------ приём датаграммы

    void datagram(const address& from, const u8* p_in, size_t n_in)
    {
        if (n_in < 2)
            return;
        const u8* p = p_in;
        size_t n = n_in;
#if defined(DP8_STANDALONE)
        std::vector<u8> mutated;
        if (test_fuzz && int(rng()() % 100) < test_fuzz)
        {
            // Порча входящей датаграммы: перевороты байт, обрезка, хвост из мусора, заполнение нулями/единицами.
            mutated.assign(p_in, p_in + n_in);
            auto& r = rng();
            switch (r() % 6)
            {
            case 0:
            case 1:
                for (u32 k = 1 + r() % 8; k; --k)
                    mutated[r() % mutated.size()] ^= u8(1u << (r() % 8));
                break;
            case 2: mutated.resize(1 + r() % mutated.size()); break;
            case 3:
                for (u32 k = 1 + r() % 64; k; --k)
                    mutated.push_back(u8(r()));
                break;
            case 4:
                for (u32 k = 1 + r() % 4; k; --k)
                    mutated[r() % mutated.size()] = u8(r() % 2 ? 0x00 : 0xFF);
                break;
            default:
                for (size_t i = 0; i < mutated.size(); ++i)
                    if (r() % 4 == 0)
                        mutated[i] = u8(r());
                break;
            }
            p = mutated.data();
            n = mutated.size();
            if (n < 2)
                return;
        }
        if (test_outage || (test_loss && int(rng()() % 100) < test_loss))
            return;
#endif
        if (p[0] == 0)
        {
            enumeration(from, p, n);
            return;
        }
        std::lock_guard<std::mutex> guard(lock);
        connection* c = find(from);
        if (c)
        {
            const u64 now = now_ms();
            // Связь вернулась после пропуска: повторить сейчас, а не через 5 секунд, до которых вырос шаг повторов.
            if (now - c->last_recv > 1000)
                for (tx_frame& f : c->inflight)
                {
                    f.retries = std::min<u32>(f.retries, 2);
                    f.next_retry = std::min(f.next_retry, now + 10);
                }
            c->last_recv = now;
            c->stats.bytes_received += u32(n);
        }
        if (p[0] & CFRAME)
            cframe(from, c, p, n);
        else if ((p[0] & CMD_DATA) && c)
            dframe(*c, p, n);
    }

    // ------------------------------------------------------------ поиск хостов ([MC-DPLHP])

    void enumeration(const address& from, const u8* p, size_t n)
    {
        reader r(p, n);
        r.r8();
        const u8 command = r.r8();
        const u16 payload = r.r16();
        if (command == ENUM_QUERY && is_server)
        {
            const u8 type = r.r8();
            if (!r.ok)
                return;
            if (type == 1)
            {
                guid application;
                r.rguid(application);
                if (!r.ok || application != desc.application)
                    return;
            }
            else if (type != 2)
                return;
            server_handler* handler;
            {
                std::lock_guard<std::mutex> guard(lock);
                handler = sv;
            }
            const bool answer = handler && handler->dp_enum_query(from, p + r.off, u32(r.left()));
            if (!answer)
                return;
            std::lock_guard<std::mutex> guard(lock);
            if (!source_allowed(from.ip, 5.0, 10.0))
                return; // поток запросов с одного адреса
            enum_response(from, payload);
        }
        else if (command == ENUM_RESPONSE && !is_server)
        {
            std::lock_guard<std::mutex> guard(lock);
            if (payload != enum_payload)
                return;
            const u8* base = p + 4; // смещения -- от ReplyOffset
            const size_t size = n - 4;
            r.r32(); // ReplyOffset
            r.r32(); // ResponseSize
            if (r.r32() != 0x50)
                return;
            enum_result res;
            res.from = from;
            app_desc& d = res.desc;
            d.flags = r.r32();
            d.max_players = r.r32();
            d.current_players = r.r32();
            const u32 name_off = r.r32(), name_size = r.r32();
            r.r32();
            r.r32(); // пароль
            r.r32();
            r.r32(); // зарезервировано
            const u32 res_off = r.r32(), res_size = r.r32();
            r.rguid(d.instance);
            r.rguid(d.application);
            const u8* name = nullptr;
            const u8* reserved = nullptr;
            if (!r.ok || !field(base, size, name_off, name_size, name) || !field(base, size, res_off, res_size, reserved))
                return;
            if (name)
                d.session_name = wide(name, name_size);
            if (reserved)
                d.app_reserved.assign(reserved, reserved + res_size);
            if (found.size() >= MAX_ENUM_RESULTS)
                return;
            for (const enum_result& known : found)
                if (known.desc.instance == d.instance)
                    return;
            found.push_back(std::move(res));
            cv.notify_all();
        }
    }

    void enum_response(const address& to, u16 payload)
    {
        writer w;
        w.w8(0);
        w.w8(ENUM_RESPONSE);
        w.w16(payload);
        w.w32(0); // ReplyOffset: ApplicationData нет
        w.w32(0);
        w.w32(0x50);
        w.w32(desc.flags);
        w.w32(desc.max_players);
        w.w32(desc.current_players);
        const size_t name_at = w.size();
        w.w32(0);
        w.w32(0);
        w.w32(0);
        w.w32(0); // пароль в ответе не бывает
        w.w32(0);
        w.w32(0);
        const size_t res_at = w.size();
        w.w32(0);
        w.w32(0);
        w.wguid(desc.instance);
        w.wguid(desc.application);
        if (!desc.session_name.empty())
        {
            w.put32(name_at, u32(w.size() - 4));
            w.wstr(desc.session_name);
            w.put32(name_at + 4, u32((desc.session_name.size() + 1) * 2));
        }
        if (!desc.app_reserved.empty())
        {
            w.put32(res_at, u32(w.size() - 4));
            w.bytes(desc.app_reserved.data(), desc.app_reserved.size());
            w.put32(res_at + 4, u32(desc.app_reserved.size()));
        }
        raw_send(to, w.b.data(), w.size());
    }

    // ------------------------------------------------------------ CFRAME

    void send_cframe(connection& c, u8 op, bool poll, u8 msg_id, u8 rsp_id)
    {
        writer w;
        w.w8(u8(CFRAME | (poll ? CF_POLL : 0)));
        w.w8(op);
        w.w8(msg_id);
        w.w8(rsp_id);
        w.w32(PROTOCOL_VERSION);
        w.w32(c.sess);
        w.w32(u32(now_ms()));
        raw_send(c.addr, w.b.data(), w.size());
    }

    void cframe(const address& from, connection* c, const u8* p, size_t n)
    {
        const u8 command = p[0];
        const u8 op = p[1];
        if (op == OP_SACK)
        {
            if (!c || n < 12)
                return;
            reader r(p, n);
            r.skip(2);
            const u8 flags = r.r8();
            r.r8(); // bRetry
            const u8 nseq = r.r8();
            const u8 nrcv = r.r8();
            r.skip(2);
            r.r32();
            u64 sack = 0, sendmask = 0;
            if (flags & SACK_SACK1)
                sack |= r.r32();
            if (flags & SACK_SACK2)
                sack |= u64(r.r32()) << 32;
            if (flags & SACK_SEND1)
                sendmask |= r.r32();
            if (flags & SACK_SEND2)
                sendmask |= u64(r.r32()) << 32;
            if (!r.ok)
                return;
            if (c->st == link::accepting)
                opened(*c);
            if (g_dp_trace > 0)
            {
                --g_dp_trace;
                dp_log("~ dp8 RX SACK flags=0x%02x nseq=%u nrcv=%u sack=%llx send=%llx | next_recv=%u", flags, nseq, nrcv,
                    (unsigned long long)sack, (unsigned long long)sendmask, c->next_recv);
            }
            c->peer_nseq = nseq;
            acknowledged(*c, nrcv, sack);
            skipped(*c, nseq, sendmask);
            if (command & CF_POLL)
                c->ack_now = true;
            deliver_ready(*c);
            flush_ack(*c);
            return;
        }
        if (n < 16)
            return;
        const u8 msg_id = p[2];
        const u32 version = get32(p + 4);
        const u32 sess = get32(p + 8);
        const bool poll = (command & CF_POLL) != 0;

        switch (op)
        {
        case OP_CONNECT:
        {
            if (!is_server || (version >> 16) != 1)
                return;
            if (c && c->sess != sess)
            {
                // Игрок перезапустился с того же адреса: старое соединение умерло.
                // Без HARD_DISCONNECT -- он оборвал бы новое подключение.
                drop(*c, true, "повторный CONNECT с новой сессией");
                c = nullptr;
            }
            if (!c)
            {
                size_t half_open = 0, from_ip = 0, half_from_ip = 0;
                for (const auto& other : conns)
                {
                    const bool pending = other->st != link::open && other->st != link::dead;
                    if (pending)
                        ++half_open;
                    if (other->addr.ip == from.ip && other->st != link::dead)
                    {
                        ++from_ip;
                        if (pending)
                            ++half_from_ip;
                    }
                }
                if (conns.size() >= MAX_CONNECTIONS || half_open >= MAX_HALF_OPEN)
                    return; // поток поддельных CONNECT
                // Один адрес не занимает все места: несколько устройств за одним адресом -- в пределах нормы.
                if (from_ip >= 8 || half_from_ip >= 3)
                    return;
                conns.push_back(std::make_unique<connection>());
                c = conns.back().get();
                c->addr = from;
                c->st = link::accepting;
                c->sess = sess;
                c->started = now_ms();
                c->last_recv = c->started;
            }
            c->peer_version = version;
            c->peer_msg_id = msg_id;
            if (c->st == link::accepting || c->st == link::open)
            {
                send_cframe(*c, OP_CONNECTED, true, 0, msg_id);
                c->cf_next = now_ms() + c->cf_interval;
            }
            break;
        }
        case OP_CONNECTED:
        case OP_CONNECTED_SIGNED:
        {
            if (!c || sess != c->sess)
                return;
            if (op == OP_CONNECTED_SIGNED)
            {
                dp_log("! dp8: %s требует подписи пакетов -- не поддерживается", from.to_string().c_str());
                return;
            }
            if (c->st == link::connecting && poll)
            {
                c->peer_version = version;
                c->peer_msg_id = msg_id;
                send_cframe(*c, OP_CONNECTED, false, u8(c->msg_id + 1), msg_id);
                opened(*c);
            }
            else if (c->st != link::connecting && !is_server && poll)
                send_cframe(*c, OP_CONNECTED, false, u8(c->msg_id + 1), msg_id);
            else if (c->st == link::accepting && !poll)
                opened(*c);
            break;
        }
        case OP_HARD_DISCONNECT:
            if (c && sess == c->sess)
            {
                send_cframe(*c, OP_HARD_DISCONNECT, false, 0, 0);
                drop(*c, true, "пришёл HARD_DISCONNECT");
            }
            break;
        default: break;
        }
    }

    // ------------------------------------------------------------ DFRAME: приём

    void dframe(connection& c, const u8* p, size_t n)
    {
        if (c.st == link::connecting || c.st == link::dead)
            return;
        if (c.st == link::accepting)
            opened(c);

        reader r(p, n);
        const u8 command = r.r8();
        const u8 control = r.r8();
        const u8 seq = r.r8();
        const u8 nrcv = r.r8();
        u64 sack = 0, sendmask = 0;
        if (control & CTL_SACK1)
            sack |= r.r32();
        if (control & CTL_SACK2)
            sack |= u64(r.r32()) << 32;
        if (control & CTL_SEND1)
            sendmask |= r.r32();
        if (control & CTL_SEND2)
            sendmask |= u64(r.r32()) << 32;
        if (!r.ok)
            return;

        {
            const u8 ahead_dbg = u8(seq - c.next_recv);
            if (ahead_dbg != 0 && ahead_dbg < 64 && !c.rx[seq].present && g_dp_trace <= 0)
                g_dp_trace = 150;
            if (g_dp_trace > 0)
            {
                --g_dp_trace;
                dp_log("~ dp8 RX кадр seq=%u cmd=0x%02x ctl=0x%02x nrcv=%u sack=%llx send=%llx | next_recv=%u впереди=%u есть=%d длина=%zu",
                    seq, command, control, nrcv, (unsigned long long)sack, (unsigned long long)sendmask, c.next_recv,
                    ahead_dbg, int(c.rx[seq].present), n - r.off);
            }
        }
        acknowledged(c, nrcv, sack);
        skipped(c, seq, sendmask);

        if (command & CMD_POLL)
        {
            c.ack_now = true;
            c.ack_retry = (control & CTL_RETRY) != 0;
        }

        if (u8(u8(seq + 1) - c.peer_nseq) < 128)
            c.peer_nseq = u8(seq + 1);
        if (!(command & CMD_RELIABLE))
            c.peer_unreliable = true;
        const u8 ahead = u8(seq - c.next_recv);
        if (ahead >= 64)
            c.ack_now = true; // старый повтор: подтвердить ещё раз
        else if (!c.rx[seq].present)
        {
            rx_slot& s = c.rx[seq];
            s.present = true;
            s.lost = false;
            s.cmd = command;
            s.ctl = control;
            s.data.assign(p + r.off, p + n);
            if (ahead)
                c.ack_now = true; // дыра: пусть отправитель узнает по маске
            else
                // Подтверждаем сразу, без задержки в 20 мс: оригинальный сервер ТЧ считает пинг клиента (а по нему --
                // частоту обновлений) по скорости подтверждений надёжных кадров и видел 161 мс при реальных 1-5 (7.11).
                c.ack_now = true;
        }
        deliver_ready(c);
        flush_ack(c);
    }

    // Подтверждено всё до nrcv и выборочно -- по маске.
    void acknowledged(connection& c, u8 nrcv, u64 sack)
    {
        const u64 now = now_ms();
        while (!c.inflight.empty())
        {
            const u8 behind = u8(nrcv - c.inflight.front().seq);
            if (behind == 0 || behind > 64)
                break;
            tx_frame& f = c.inflight.front();
            if (!f.retries && !f.sacked)
            {
                const u32 sample = u32(std::min<u64>(now - f.first_sent, 5000));
                c.srtt = c.rtt_valid ? (c.srtt * 7 + sample) / 8 : sample;
                c.rtt_valid = true;
            }
            c.inflight.pop_front();
        }
        pump(c); // окно освободилось -- следующие из очереди
        if (!sack)
            return;
        for (tx_frame& f : c.inflight)
        {
            const u8 d = u8(f.seq - nrcv - 1);
            if (d < 64 && (sack >> d) & 1)
                f.sacked = true;
        }
        // Первый неподтверждённый перед подтверждёнными -- скорее всего потерян.
        if (!c.inflight.empty() && !c.inflight.front().sacked)
            c.inflight.front().next_retry = std::min(c.inflight.front().next_retry, now + 10);
    }

    // Ненадёжные кадры, которые отправитель не повторит: бит i -- кадр base-1-i.
    void skipped(connection& c, u8 base, u64 mask)
    {
        for (u32 i = 0; mask && i < 64; ++i, mask >>= 1)
        {
            if (!(mask & 1))
                continue;
            const u8 seq = u8(base - 1 - i);
            if (u8(seq - c.next_recv) < 64 && !c.rx[seq].present)
                c.rx[seq].lost = true;
        }
    }

    void deliver_ready(connection& c)
    {
        for (;;)
        {
            rx_slot& s = c.rx[c.next_recv];
            if (!s.present && !s.lost)
                break;
            if (s.present)
                frame_payload(c, s.cmd, s.ctl, s.data);
            else if (c.assembling)
                c.asm_bad = true;
            s.present = s.lost = false;
            s.data.clear();
            ++c.next_recv;
            if (!c.ack_due)
                c.ack_due = now_ms() + 20;
        }
    }

    void frame_payload(connection& c, u8 cmd, u8 ctl, std::vector<u8>& data)
    {
        if (ctl & CTL_KEEPALIVE)
        {
            const bool with_session = data.size() == 4 && get32(data.data()) == c.sess;
            if (data.empty() || with_session)
                return;
        }
        if (ctl & CTL_END_STREAM)
        {
            c.end_recv = true;
            dp_log("- dp8: %s прислал END_STREAM", c.addr.to_string().c_str());
            if (c.st == link::open)
                begin_close(c);
            if (!data.empty())
                message(c, cmd, data.data(), data.size());
            return;
        }
        if (ctl & CTL_COALESCE)
        {
            coalesced(c, data.data(), data.size());
            return;
        }
        const bool first = (cmd & CMD_NEW_MSG) != 0;
        const bool last = (cmd & CMD_END_MSG) != 0;
        if (first && last)
        {
            message(c, cmd, data.data(), data.size());
            return;
        }
        if (first)
        {
            c.assembling = true;
            c.asm_bad = false;
            c.asm_cmd = cmd;
            c.asm_buf = data;
            return;
        }
        if (!c.assembling)
            return;
        if (c.asm_buf.size() + data.size() > MAX_MESSAGE)
        {
            c.asm_bad = true; // сообщение без конца -- не копить память
            c.asm_buf.clear();
        }
        if (!c.asm_bad)
            c.asm_buf.insert(c.asm_buf.end(), data.begin(), data.end());
        if (last)
        {
            if (!c.asm_bad)
                message(c, c.asm_cmd, c.asm_buf.data(), c.asm_buf.size());
            c.assembling = false;
            c.asm_buf.clear();
        }
    }

    void coalesced(connection& c, const u8* p, size_t n)
    {
        u8 sizes_cmd[32];
        u32 sizes[32];
        u32 count = 0;
        size_t off = 0;
        while (count < 32 && off + 2 <= n)
        {
            const u8 size_lo = p[off];
            const u8 cmd = p[off + 1];
            off += 2;
            sizes[count] = size_lo | (u32(cmd & 0x38) << 5);
            sizes_cmd[count] = cmd;
            ++count;
            if (cmd & 0x01)
                break;
        }
        if (count & 1)
            off += 2;
        for (u32 i = 0; i < count; ++i)
        {
            if (off + sizes[i] > n)
                return;
            const u8 cmd = u8((sizes_cmd[i] & (CMD_USER_1 | CMD_USER_2)) | CMD_NEW_MSG | CMD_END_MSG);
            message(c, cmd, p + off, sizes[i]);
            off += sizes[i];
            if (i + 1 < count)
                off = (off + 3) & ~size_t(3);
        }
    }

    // Целое сообщение: ядру (USER_1), голосу (USER_2 -- не нужен) или игре.
    void message(connection& c, u8 cmd, const u8* p, size_t n)
    {
        ++c.stats.msgs_received;
        if (cmd & CMD_USER_1)
        {
            core_message(c, p, n);
            return;
        }
        if ((cmd & CMD_USER_2) || c.cs != core::playing || !n)
            return;
        event e(event::receive);
        e.dpnid = c.dpnid;
        e.data.assign(p, p + n);
        events.push_back(std::move(e));
    }

    // ------------------------------------------------------------ DFRAME: отправка

    void queue_message(connection& c, const u8* p, size_t n, u8 user)
    {
        size_t off = 0;
        do
        {
            const size_t part = std::min(MAX_PAYLOAD, n - off);
            tx_frame f;
            f.cmd = u8(CMD_DATA | CMD_RELIABLE | CMD_SEQUENTIAL | user);
            if (off == 0)
                f.cmd |= CMD_NEW_MSG;
            if (off + part == n)
            {
                f.cmd |= CMD_END_MSG;
                f.last_of_message = true;
            }
            f.data.assign(p + off, p + off + part);
            c.waiting.push_back(std::move(f));
            off += part;
        } while (off < n);
        ++c.waiting_msgs;
        ++c.stats.msgs_sent;
        pump(c);
    }

    void queue_control(connection& c, u8 control)
    {
        tx_frame f;
        f.cmd = CMD_DATA | CMD_RELIABLE | CMD_SEQUENTIAL | CMD_NEW_MSG | CMD_END_MSG;
        f.ctl = control;
        if ((control & CTL_KEEPALIVE) && c.peer_version >= 0x00010005)
        {
            writer w;
            w.w32(c.sess);
            f.data = w.b;
        }
        c.waiting.push_back(std::move(f));
        pump(c);
    }

    u64 sack_mask(const connection& c) const
    {
        u64 mask = 0;
        for (u32 i = 0; i < 64; ++i)
            if (c.rx[u8(c.next_recv + 1 + i)].present)
                mask |= u64(1) << i;
        return mask;
    }

    void pump(connection& c)
    {
        if (c.st != link::open && c.st != link::closing)
            return;
        while (!c.waiting.empty() && c.inflight.size() < WINDOW)
        {
            tx_frame f = std::move(c.waiting.front());
            c.waiting.pop_front();
            if (f.last_of_message && c.waiting_msgs)
                --c.waiting_msgs;
            f.seq = c.next_send++;
            f.first_sent = now_ms();
            transmit(c, f, c.waiting.empty() || c.inflight.size() + 1 >= WINDOW);
            f.next_retry = f.first_sent + rto(c, 0);
            c.inflight.push_back(std::move(f));
        }
    }

    u32 rto(const connection& c, u32 retries) const
    {
        // Настоящий DirectPlay подтверждает пачкой раз в ~30-100 мс; при пороге 100 мс шла лавина лишних повторов (7.11).
        u32 base = std::max<u32>(250, c.srtt * 5 / 2 + 50);
        if (retries > 2)
            base <<= std::min<u32>(retries - 2, 5);
        return std::max(std::min(base, MAX_RTO), std::min<u32>(c.srtt * 5 / 2 + 50, 5000)); // медленную сеть не заваливать
    }

    void transmit(connection& c, const tx_frame& f, bool poll)
    {
        {
            static int tx_trace = 0;
            if (f.seq >= 66 && f.seq <= 90 && f.retries < 2 && tx_trace < 80)
            {
                ++tx_trace;
                dp_log("~ dp8 TX кадр seq=%u cmd=0x%02x ctl=0x%02x повторов=%u длина=%zu в полёте=%zu первые байты: %02x %02x %02x %02x %02x %02x %02x %02x",
                    f.seq, f.cmd, f.ctl, f.retries, f.data.size(), c.inflight.size(),
                    f.data.size() > 0 ? f.data[0] : 0, f.data.size() > 1 ? f.data[1] : 0, f.data.size() > 2 ? f.data[2] : 0,
                    f.data.size() > 3 ? f.data[3] : 0, f.data.size() > 4 ? f.data[4] : 0, f.data.size() > 5 ? f.data[5] : 0,
                    f.data.size() > 6 ? f.data[6] : 0, f.data.size() > 7 ? f.data[7] : 0);
            }
        }
        const u64 mask = sack_mask(c);
        writer w;
        u8 control = f.ctl;
        if (f.retries)
            control |= CTL_RETRY;
        if (u32(mask))
            control |= CTL_SACK1;
        if (u32(mask >> 32))
            control |= CTL_SACK2;
        w.w8(u8(f.cmd | (poll ? CMD_POLL : 0)));
        w.w8(control);
        w.w8(f.seq);
        w.w8(c.next_recv);
        if (control & CTL_SACK1)
            w.w32(u32(mask));
        if (control & CTL_SACK2)
            w.w32(u32(mask >> 32));
        w.bytes(f.data.data(), f.data.size());
        raw_send(c.addr, w.b.data(), w.size());
        c.stats.bytes_sent += u32(w.size());
        c.last_sent = now_ms();
        c.ack_now = false; // подтверждение уехало с кадром
        c.ack_due = 0;
    }

    void flush_ack(connection& c)
    {
        if (!c.ack_now)
            return;
        send_sack(c);
    }

    void send_sack(connection& c)
    {
        const u64 mask = sack_mask(c);
        writer w;
        u8 flags = SACK_RESPONSE;
        if (u32(mask))
            flags |= SACK_SACK1;
        if (u32(mask >> 32))
            flags |= SACK_SACK2;
        w.w8(CFRAME);
        w.w8(OP_SACK);
        w.w8(flags);
        w.w8(c.ack_retry ? 1 : 0);
        w.w8(c.next_send);
        w.w8(c.next_recv);
        w.w16(0);
        w.w32(u32(now_ms()));
        if (flags & SACK_SACK1)
            w.w32(u32(mask));
        if (flags & SACK_SACK2)
            w.w32(u32(mask >> 32));
        raw_send(c.addr, w.b.data(), w.size());
        c.ack_now = false;
        c.ack_retry = false;
        c.ack_due = 0;
    }

    // ------------------------------------------------------------ жизнь соединения

    void opened(connection& c)
    {
        c.st = link::open;
        c.last_recv = now_ms();
        queue_control(c, CTL_KEEPALIVE); // как dpnet: первым кадром -- keep-alive с номером 0
        if (is_server)
            c.cs = core::wait_info;
        else
        {
            c.cs = core::wait_reply;
            send_connect_info(c);
        }
    }

    void begin_close(connection& c)
    {
        if (c.st != link::open)
            return;
        c.st = link::closing;
        c.close_deadline = now_ms() + CLOSE_TIMEOUT;
        queue_control(c, CTL_END_STREAM);
    }

    // Соединения больше нет. graceful -- другая сторона знает.
    void drop(connection& c, bool graceful, const char* why)
    {
        if (c.st == link::dead)
            return;
        dp_log("- dp8: %s -- соединение закрыто: %s", c.addr.to_string().c_str(), why);
        if (!graceful && c.st != link::connecting)
            send_cframe(c, OP_HARD_DISCONNECT, false, 0, 0);
        c.st = link::dead;
        if (is_server)
        {
            if (c.cs == core::playing)
            {
                if (desc.current_players)
                    --desc.current_players;
                event e(event::destroy);
                e.dpnid = c.dpnid;
                events.push_back(std::move(e));
            }
        }
        else if (&c == server_conn)
        {
            if (connect_hr == 1)
                connect_hr = ERR_NOCONNECTION;
            else if (c.cs == core::playing && !c.terminated)
            {
                event e(event::terminate);
                e.hr = ERR_CONNECTIONLOST;
                events.push_back(std::move(e));
            }
            server_conn = nullptr;
            cv.notify_all();
        }
        c.cs = core::none;
    }

    void timers(u64 now)
    {
        for (auto& ptr : conns)
        {
            connection& c = *ptr;
            switch (c.st)
            {
            case link::connecting:
            case link::accepting:
                if (now - c.started > CONNECT_TIMEOUT)
                {
                    drop(c, true, "нет ответа на CONNECT");
                    break;
                }
                if (now >= c.cf_next)
                {
                    if (c.st == link::connecting)
                    {
                        ++c.msg_id;
                        send_cframe(c, OP_CONNECT, true, c.msg_id, 0);
                    }
                    else
                        send_cframe(c, OP_CONNECTED, true, 0, c.peer_msg_id);
                    c.cf_interval = std::min<u32>(c.cf_interval * 2, 2000);
                    c.cf_next = now + c.cf_interval;
                }
                break;
            case link::open:
            case link::closing:
            {
                for (tx_frame& f : c.inflight)
                {
                    if (f.sacked || now < f.next_retry)
                        continue;
                    if (now - f.first_sent > LOST_AFTER)
                    {
                        dp_log("! dp8: %s не отвечает -- соединение потеряно", c.addr.to_string().c_str());
                        drop(c, false, "кадр не подтверждён после всех повторов");
                        break;
                    }
                    ++f.retries;
                    ++c.stats.retried;
                    transmit(c, f, true);
                    f.next_retry = now + rto(c, f.retries);
                }
                if (c.st == link::dead)
                    break;
                if (c.ack_due && now >= c.ack_due)
                    send_sack(c);
                {
                    // Дыра в приёме. Оригинальный DirectPlay не повторяет потерянные ненадёжные кадры и сообщает об этом
                    // лишь в маске следующего кадра с данными; если следом ничего не идёт (потерян хвост), мы ждали вечно --
                    // приём вставал на ~минуту (7.11). Дыру старше HOLE_TIMEOUT считаем потерянной -- но только у такого
                    // собеседника. Наша сторона шлёт всё надёжно и повторяет до подтверждения или разрыва: при потерях
                    // третий повтор идёт позже HOLE_TIMEOUT, и приёмник молча выбрасывал нужные сообщения (появление
                    // объекта, событие) -- миры расходились, и игра вылетала или отключалась (проверка: 10% потерь,
                    // пропадало 5 сообщений из 1500).
                    const u8 gap = u8(c.peer_nseq - c.next_recv);
                    if (c.peer_unreliable && gap >= 1 && gap < 64 && !c.rx[c.next_recv].present && !c.rx[c.next_recv].lost)
                    {
                        if (!c.hole_since)
                            c.hole_since = now;
                        else if (now - c.hole_since > HOLE_TIMEOUT)
                        {
                            for (u8 i = 0; i < gap; ++i)
                            {
                                rx_slot& hs = c.rx[u8(c.next_recv + i)];
                                if (!hs.present)
                                    hs.lost = true;
                            }
                            c.hole_since = 0;
                            c.ack_now = true;
                            deliver_ready(c);
                            flush_ack(c);
                        }
                    }
                    else
                        c.hole_since = 0;
                }
                if (c.st == link::closing)
                {
                    // Наш END_STREAM подтверждён, их пришёл -- или время вышло.
                    const bool done = c.inflight.empty() && c.waiting.empty() && c.end_recv;
                    if (done || now >= c.close_deadline)
                        drop(c, done, done ? "END_STREAM с обеих сторон" : "END_STREAM без ответа");
                }
                else if (c.inflight.empty() && c.waiting.empty() && now - c.last_sent > KEEPALIVE_IDLE)
                {
                    // Простой: вместо keep-alive-кадра (он занимал номер последовательности, и настоящий DirectPlay оригинального
                    // сервера ТЧ его не подтверждал -- «принято до» навсегда застывало, наши кадры повторялись лавиной,
                    // обновления на минуту пропадали, 7.11) шлём пакет подтверждения: он номера не занимает и связь поддерживает.
                    send_sack(c);
                    c.last_sent = now;
                }
                break;
            }
            case link::dead: break;
            }
        }
        conns.erase(std::remove_if(conns.begin(), conns.end(),
                        [](const std::unique_ptr<connection>& c) { return c->st == link::dead; }),
            conns.end());
    }

    // ------------------------------------------------------------ ядро ([MC-DPL8CS])

    void core_send(connection& c, const writer& w) { queue_message(c, w.b.data(), w.size(), CMD_USER_1); }

    void send_connect_info(connection& c)
    {
        // DN_INTERNAL_MESSAGE_PLAYER_CONNECT_INFO_EX; смещения -- от конца dwPacketType.
        writer w;
        w.w32(DN_CONNECT_INFO);
        w.w32(PLAYER_CLIENT);
        w.w32(DNET_VERSION);
        const size_t fields = w.size();
        for (int i = 0; i < 10; ++i)
            w.w32(0); // имя, данные, пароль, данные подключения, URL
        w.wguid(session.instance);
        w.wguid(session.application);
        w.w32(0);
        w.w32(0); // альтернативных адресов нет
        const auto put = [&](size_t slot, size_t size) {
            w.put32(fields + slot * 8, u32(w.size() - 4 - size));
            w.put32(fields + slot * 8 + 4, u32(size));
        };
        if (!c.name.empty())
        {
            w.wstr(c.name);
            put(0, (c.name.size() + 1) * 2);
        }
        if (!c.player_data.empty())
        {
            w.bytes(c.player_data.data(), c.player_data.size());
            put(1, c.player_data.size());
        }
        if (!session.password.empty())
        {
            w.wstr(session.password);
            put(2, (session.password.size() + 1) * 2);
        }
        core_send(c, w);
    }

    void send_connect_failed(connection& c, hresult hr, const std::string& text)
    {
        writer w;
        w.w32(DN_CONNECT_FAILED);
        w.w32(u32(hr));
        w.w32(text.empty() ? 0 : 12);
        w.w32(u32(text.empty() ? 0 : text.size() + 1));
        if (!text.empty())
            w.bytes(text.c_str(), text.size() + 1);
        core_send(c, w);
        c.cs = core::failed;
        begin_close(c);
    }

    void core_message(connection& c, const u8* p, size_t n)
    {
        if (n < 4)
            return;
        const u32 type = get32(p);
        const u8* base = p + 4; // смещения -- от конца dwPacketType
        const size_t size = n - 4;
        reader r(base, size);

        if (is_server)
        {
            if (type == DN_CONNECT_INFO && c.cs == core::wait_info)
            {
                r.r32(); // dwFlags
                c.dnet_version = r.r32();
                const u32 name_off = r.r32(), name_size = r.r32();
                const u32 data_off = r.r32(), data_size = r.r32();
                const u32 pass_off = r.r32(), pass_size = r.r32();
                r.skip(16); // данные подключения, URL
                guid instance, application;
                r.rguid(instance);
                r.rguid(application);
                const u8 *name, *data, *pass;
                if (!r.ok || !field(base, size, name_off, name_size, name) ||
                    !field(base, size, data_off, data_size, data) || !field(base, size, pass_off, pass_size, pass))
                {
                    send_connect_failed(c, ERR_GENERIC, {});
                    return;
                }
                if ((name && name_size > MAX_NAME_BYTES) || (data && data_size > MAX_PLAYER_DATA) ||
                    (pass && pass_size > MAX_NAME_BYTES))
                {
                    send_connect_failed(c, ERR_GENERIC, {});
                    return;
                }
                c.name = name ? wide(name, name_size) : std::u16string();
                if (data)
                    c.player_data.assign(data, data + data_size);
                const std::u16string password = pass ? wide(pass, pass_size) : std::u16string();

                hresult hr = OK;
                if (application != desc.application)
                    hr = ERR_INVALIDAPPLICATION;
                else if (!instance.empty() && instance != desc.instance)
                    hr = ERR_INVALIDINSTANCE;
                else if ((desc.flags & SESSION_REQUIREPASSWORD) && password != desc.password)
                    hr = ERR_INVALIDPASSWORD;
                else if (desc.max_players && desc.current_players >= desc.max_players)
                    hr = ERR_SESSIONFULL;
                if (hr != OK)
                {
                    dp_log("! dp8: %s отказано (0x%08x)", c.addr.to_string().c_str(), u32(hr));
                    send_connect_failed(c, hr, {});
                    return;
                }
                c.cs = core::indicating;
                event e(event::indicate);
                e.addr = c.addr;
                events.push_back(std::move(e));
            }
            else if (type != DN_ACK_CONNECT_INFO || c.cs != core::wait_ack)
                dp_log("- dp8: %s: сообщение ядра 0x%02x в состоянии %d -- пропущено", c.addr.to_string().c_str(),
                    type, int(c.cs));
            else
            {
                c.cs = core::playing;
                ++desc.current_players;
                event e(event::create);
                e.dpnid = c.dpnid;
                e.name = c.name;
                e.data = c.player_data;
                events.push_back(std::move(e));
            }
            return;
        }

        // клиент
        if (type == DN_SEND_CONNECT_INFO && c.cs == core::wait_reply)
        {
            const u32 reply_off = r.r32(), reply_size = r.r32();
            if (r.r32() != 0x50)
                return;
            app_desc& d = session;
            d.flags = r.r32();
            d.max_players = r.r32();
            d.current_players = r.r32();
            const u32 name_off = r.r32(), name_size = r.r32();
            r.skip(16); // пароль, зарезервировано
            const u32 res_off = r.r32(), res_size = r.r32();
            r.rguid(d.instance);
            r.rguid(d.application);
            c.dpnid = r.r32();
            const u8 *name, *reserved, *reply_data;
            if (!r.ok || !field(base, size, name_off, name_size, name) ||
                !field(base, size, res_off, res_size, reserved) ||
                !field(base, size, reply_off, reply_size, reply_data))
                return;
            d.session_name = name ? wide(name, name_size) : std::u16string();
            d.app_reserved.clear();
            if (reserved)
                d.app_reserved.assign(reserved, reserved + res_size);
            if (reply_data)
                reply.assign(reinterpret_cast<const char*>(reply_data), reply_size);

            writer w;
            w.w32(DN_ACK_CONNECT_INFO);
            core_send(c, w);
            c.cs = core::playing;
            connect_hr = OK;
            cv.notify_all();
        }
        else if (type == DN_CONNECT_FAILED && c.cs == core::wait_reply)
        {
            const hresult hr = hresult(r.r32());
            const u32 reply_off = r.r32(), reply_size = r.r32();
            const u8* reply_data;
            if (r.ok && field(base, size, reply_off, reply_size, reply_data) && reply_data)
                reply.assign(reinterpret_cast<const char*>(reply_data), reply_size);
            c.cs = core::failed;
            connect_hr = hr != OK ? hr : ERR_GENERIC;
            cv.notify_all();
            begin_close(c);
        }
        else if (type == DN_TERMINATE_SESSION && c.cs == core::playing)
        {
            dp_log("- dp8: сервер завершил сессию");
            const u32 data_off = r.r32(), data_size = r.r32();
            const u8* data;
            event e(event::terminate);
            e.hr = ERR_HOSTTERMINATEDSESSION;
            if (r.ok && field(base, size, data_off, data_size, data) && data)
                e.data.assign(data, data + data_size);
            events.push_back(std::move(e));
            c.terminated = true;
        }
    }

    void finish_accept(connection& c, bool accept, const std::string& text)
    {
        if (!accept)
        {
            dp_log("- dp8: %s не пущен игрой: %s", c.addr.to_string().c_str(), text.c_str());
            send_connect_failed(c, ERR_HOSTREJECTEDCONNECTION, text);
            return;
        }
        if (desc.max_players && desc.current_players >= desc.max_players)
        {
            send_connect_failed(c, ERR_SESSIONFULL, {});
            return;
        }
        ++nt_version;
        ++nt_index;
        c.dpnid = ((nt_version << 20) | nt_index) ^ desc.instance.first32();

        // DN_SEND_CONNECT_INFO: описание сессии и таблица имён из двух записей.
        writer w;
        w.w32(DN_SEND_CONNECT_INFO);
        w.w32(0); // ответа приложения нет
        w.w32(0);
        w.w32(0x50);
        w.w32(desc.flags);
        w.w32(desc.max_players);
        w.w32(desc.current_players + 1);
        const size_t session_name_at = w.size();
        w.w32(0);
        w.w32(0);
        for (int i = 0; i < 4; ++i)
            w.w32(0); // пароль и зарезервированное не пересылаются
        const size_t reserved_at = w.size();
        w.w32(0);
        w.w32(0);
        w.wguid(desc.instance);
        w.wguid(desc.application);
        w.w32(c.dpnid);
        w.w32(nt_version);
        w.w32(0);
        w.w32(2); // записей
        w.w32(0); // членств в группах
        struct entry_at
        {
            size_t name, data;
        };
        const auto entry = [&](u32 dpnid, u32 flags, u32 version, u32 dnet) {
            w.w32(dpnid);
            w.w32(0);
            w.w32(flags);
            w.w32(version);
            w.w32(0);
            w.w32(dnet);
            const entry_at at{ w.size(), w.size() + 8 };
            for (int i = 0; i < 6; ++i)
                w.w32(0);
            return at;
        };
        const entry_at sv_at = entry(server_dpnid, NT_FLAG_HOST | NT_FLAG_SERVER, 2, DNET_VERSION);
        const entry_at cl_at = entry(c.dpnid, NT_FLAG_CLIENT, nt_version, c.dnet_version ? c.dnet_version : DNET_VERSION);
        const auto put = [&](size_t at, size_t size) {
            w.put32(at, u32(w.size() - 4 - size));
            w.put32(at + 4, u32(size));
        };
        w.wstr(server_name);
        put(sv_at.name, (server_name.size() + 1) * 2);
        if (!c.name.empty())
        {
            w.wstr(c.name);
            put(cl_at.name, (c.name.size() + 1) * 2);
        }
        if (!c.player_data.empty())
        {
            w.bytes(c.player_data.data(), c.player_data.size());
            put(cl_at.data, c.player_data.size());
        }
        if (!desc.app_reserved.empty())
        {
            w.bytes(desc.app_reserved.data(), desc.app_reserved.size());
            put(reserved_at, desc.app_reserved.size());
        }
        if (!desc.session_name.empty())
        {
            w.wstr(desc.session_name);
            put(session_name_at, (desc.session_name.size() + 1) * 2);
        }
        core_send(c, w);
        c.cs = core::wait_ack;
    }
};

// ---------------------------------------------------------------- server

server::server() = default;
server::~server() { close(); }

hresult server::host(const app_desc& desc, std::uint16_t port, server_handler* handler)
{
    close();
    auto e = std::make_unique<endpoint>();
    e->is_server = true;
    e->sv = handler;
    e->desc = desc;
    e->desc.current_players = 1; // сам сервер
    if (e->desc.instance.empty())
        e->desc.instance = guid::random();
    e->server_dpnid = ((2u << 20) | 2u) ^ e->desc.instance.first32();
    if (!e->open_socket(port))
        return ERR_GENERIC;
    dp_log("- dp8: сервер на порту %u", port);
    m = std::move(e);
    return OK;
}

void server::close()
{
    if (!m)
        return;
    {
        std::lock_guard<std::mutex> guard(m->lock);
        for (auto& c : m->conns)
        {
            if (c->st != link::open)
                continue;
            if (c->cs == core::playing)
            {
                writer w;
                w.w32(DN_TERMINATE_SESSION);
                w.w32(0);
                w.w32(0);
                m->core_send(*c, w);
            }
            m->begin_close(*c);
        }
    }
    // Дать уйти прощаниям.
    const u64 until = now_ms() + 500;
    for (;;)
    {
        {
            std::lock_guard<std::mutex> guard(m->lock);
            if (m->conns.empty() || now_ms() >= until)
                break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    m->sv = nullptr;
    m->stop();
    m.reset();
}

hresult server::send_to(std::uint32_t dpnid, const void* data, std::uint32_t size, std::uint32_t)
{
    if (!m || !size)
        return ERR_GENERIC;
    std::lock_guard<std::mutex> guard(m->lock);
    connection* c = m->find_dpnid(dpnid);
    if (!c)
        return ERR_INVALIDPLAYER;
    if (c->st != link::open)
        return ERR_CONNECTIONLOST;
    m->queue_message(*c, static_cast<const u8*>(data), size, 0);
    return OK;
}

hresult server::destroy_client(std::uint32_t dpnid, const void* reason, std::uint32_t size)
{
    if (!m)
        return ERR_GENERIC;
    std::lock_guard<std::mutex> guard(m->lock);
    connection* c = m->find_dpnid(dpnid);
    if (!c)
        return ERR_INVALIDPLAYER;
    dp_log("- dp8: игра отключает %s: %.*s", c->addr.to_string().c_str(), int(size), (size && reason) ? static_cast<const char*>(reason) : "");
    writer w;
    w.w32(DN_TERMINATE_SESSION);
    if (!reason)
        size = 0;
    w.w32(size ? 8 : 0);
    w.w32(size);
    if (size)
        w.bytes(reason, size);
    m->core_send(*c, w);
    m->begin_close(*c);
    return OK;
}

bool server::client_address(std::uint32_t dpnid, address& out) const
{
    if (!m)
        return false;
    std::lock_guard<std::mutex> guard(m->lock);
    const connection* c = m->find_dpnid(dpnid);
    if (!c)
        return false;
    out = c->addr;
    return true;
}

std::uint32_t server::send_queue(std::uint32_t dpnid) const
{
    if (!m)
        return 0;
    std::lock_guard<std::mutex> guard(m->lock);
    const connection* c = m->find_dpnid(dpnid);
    return c ? c->waiting_msgs : 0;
}

bool server::stats(std::uint32_t dpnid, link_stats& out) const
{
    if (!m)
        return false;
    std::lock_guard<std::mutex> guard(m->lock);
    const connection* c = m->find_dpnid(dpnid);
    if (!c)
        return false;
    out = c->stats;
    out.rtt_ms = c->srtt;
    return true;
}

// ---------------------------------------------------------------- client

client::client() = default;
client::~client() { close(); }

hresult client::bind(std::uint16_t port)
{
    close();
    auto e = std::make_unique<endpoint>();
    if (!e->open_socket(port))
        return ERR_GENERIC;
    m = std::move(e);
    return OK;
}

hresult client::enum_hosts(const address& to, const guid& application, const void* payload, std::uint32_t size,
    std::uint32_t count, std::uint32_t retry_ms, std::vector<enum_result>& out)
{
    out.clear();
    if (!m)
        return ERR_GENERIC;
    std::unique_lock<std::mutex> guard(m->lock);
    m->found.clear();
    m->enum_payload = u16(rng()() | 1);
    writer w;
    w.w8(0);
    w.w8(ENUM_QUERY);
    w.w16(m->enum_payload);
    if (application.empty())
        w.w8(2);
    else
    {
        w.w8(1);
        w.wguid(application);
    }
    if (size)
        w.bytes(payload, size);
    for (std::uint32_t i = 0; i < count && m->found.empty(); ++i)
    {
        m->raw_send(to, w.b.data(), w.size());
        m->cv.wait_for(guard, std::chrono::milliseconds(retry_ms), [&] { return !m->found.empty(); });
    }
    out = m->found;
    m->enum_payload = 0;
    return OK;
}

hresult client::connect(const address& to, const app_desc& wanted, const std::u16string& name, const void* data,
    std::uint32_t size, client_handler* handler, app_desc& session, std::string& reply)
{
    if (!m)
        return ERR_GENERIC;
    std::unique_lock<std::mutex> guard(m->lock);
    m->cl = handler;
    m->session = app_desc{};
    m->session.application = wanted.application;
    m->session.instance = wanted.instance;
    m->session.password = wanted.password;
    m->reply.clear();
    m->connect_hr = 1;

    m->conns.push_back(std::make_unique<connection>());
    connection& c = *m->conns.back();
    c.addr = to;
    c.st = link::connecting;
    c.sess = u32(rng()()) | 1;
    c.started = now_ms();
    c.name = name;
    if (size)
        c.player_data.assign(static_cast<const u8*>(data), static_cast<const u8*>(data) + size);
    m->server_conn = &c;
    m->send_cframe(c, OP_CONNECT, true, c.msg_id, 0);
    c.cf_next = c.started + c.cf_interval;

    m->cv.wait_for(guard, std::chrono::milliseconds(CONNECT_TIMEOUT * 2), [&] { return m->connect_hr != 1; });
    if (m->connect_hr == 1)
        m->connect_hr = ERR_TIMEDOUT;
    session = m->session;
    reply = m->reply;
    if (m->connect_hr != OK)
    {
        if (m->server_conn)
            m->drop(*m->server_conn, false, "подключение не удалось");
        return m->connect_hr;
    }
    dp_log("- dp8: подключено к %s", to.to_string().c_str());
    return OK;
}

hresult client::send(const void* data, std::uint32_t size, std::uint32_t)
{
    if (!m || !size)
        return ERR_GENERIC;
    std::lock_guard<std::mutex> guard(m->lock);
    connection* c = m->server_conn;
    if (!c || c->cs != core::playing || c->st != link::open)
        return ERR_CONNECTIONLOST;
    m->queue_message(*c, static_cast<const u8*>(data), size, 0);
    return OK;
}

void client::close()
{
    if (!m)
        return;
    {
        std::lock_guard<std::mutex> guard(m->lock);
        if (m->server_conn)
        {
            m->server_conn->terminated = true; // уходим сами -- без событий наверх
            m->begin_close(*m->server_conn);
        }
    }
    const u64 until = now_ms() + 500;
    for (;;)
    {
        {
            std::lock_guard<std::mutex> guard(m->lock);
            if (!m->server_conn || now_ms() >= until)
                break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    m->cl = nullptr;
    m->stop();
    m.reset();
}

std::uint32_t client::send_queue() const
{
    if (!m)
        return 0;
    std::lock_guard<std::mutex> guard(m->lock);
    return m->server_conn ? m->server_conn->waiting_msgs : 0;
}

bool client::stats(link_stats& out) const
{
    if (!m)
        return false;
    std::lock_guard<std::mutex> guard(m->lock);
    if (!m->server_conn)
        return false;
    out = m->server_conn->stats;
    out.rtt_ms = m->server_conn->srtt;
    {
        const auto& c = *m->server_conn;
        out.next_recv = c.next_recv;
        out.next_send = c.next_send;
        out.inflight = u32(c.inflight.size());
        out.waiting = u32(c.waiting.size());
        out.last_recv_age_ms = u32(std::min<u64>(now_ms() - c.last_recv, 0xffffffffu));
        u32 ahead = 0;
        for (u32 i = 1; i < 64; ++i)
            if (c.rx[u8(c.next_recv + i)].present)
                ++ahead;
        out.holes_ahead = ahead;
    }
    return true;
}

bool client::server_address(address& out) const
{
    if (!m)
        return false;
    std::lock_guard<std::mutex> guard(m->lock);
    if (!m->server_conn)
        return false;
    out = m->server_conn->addr;
    return true;
}
} // namespace dp8
