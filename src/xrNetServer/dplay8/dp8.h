#pragma once

// DirectPlay 8 без Windows: сетевой протокол dpnet.dll, чтобы телефон играл с
// ПК-сервером и ПК-клиентом, а телефоны -- между собой.
//
// По открытым спецификациям Microsoft:
//   [MC-DPL8R]  надёжная доставка поверх UDP (кадры CFRAME/DFRAME, подтверждения);
//   [MC-DPL8CS] ядро клиент-сервер (подключение игрока, таблица имён, завершение);
//   [MC-DPLHP]  поиск хостов (EnumQuery/EnumResponse).
// Одноранговый режим, подпись пакетов и голос не нужны X-Ray и не сделаны.

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace dp8
{
using hresult = std::int32_t;

// Коды совпадают с DPNERR_* из dplay8.h: X-Ray сверяет их по значению.
constexpr hresult make_error(std::uint32_t code) { return hresult(0x80158000u + code); }
constexpr hresult OK = 0;
constexpr hresult ERR_GENERIC = hresult(0x80004005u);
constexpr hresult ERR_CANTCREATEPLAYER = make_error(0x130);
constexpr hresult ERR_CONNECTIONLOST = make_error(0x160);
constexpr hresult ERR_HOSTREJECTEDCONNECTION = make_error(0x260);
constexpr hresult ERR_HOSTTERMINATEDSESSION = make_error(0x270);
constexpr hresult ERR_INVALIDAPPLICATION = make_error(0x300);
constexpr hresult ERR_INVALIDHOSTADDRESS = make_error(0x370);
constexpr hresult ERR_INVALIDINSTANCE = make_error(0x380);
constexpr hresult ERR_INVALIDPASSWORD = make_error(0x410);
constexpr hresult ERR_INVALIDPLAYER = make_error(0x420);
constexpr hresult ERR_INVALIDVERSION = make_error(0x460);
constexpr hresult ERR_NOCONNECTION = make_error(0x480);
constexpr hresult ERR_NORESPONSE = make_error(0x510);
constexpr hresult ERR_SESSIONFULL = make_error(0x610);
constexpr hresult ERR_TIMEDOUT = make_error(0x630);

// DPNSESSION_*
enum : std::uint32_t
{
    SESSION_CLIENT_SERVER = 0x0001,
    SESSION_MIGRATE_HOST = 0x0004,
    SESSION_NODPNSVR = 0x0040,
    SESSION_REQUIREPASSWORD = 0x0080,
};

struct guid
{
    std::uint8_t data[16]{};

    bool empty() const;
    bool operator==(const guid& other) const;
    bool operator!=(const guid& other) const { return !(*this == other); }
    std::uint32_t first32() const;
    static guid random();
};

struct address
{
    std::uint32_t ip{}; // в порядке хоста: 127.0.0.1 = 0x7F000001
    std::uint16_t port{};

    bool operator==(const address& other) const { return ip == other.ip && port == other.port; }
    std::string to_string() const;
};

// Имя хоста или IPv4 -> адрес.
bool resolve(const char* host, std::uint16_t port, address& out);

// Описание сессии (DPN_APPLICATION_DESC).
struct app_desc
{
    std::uint32_t flags{};
    std::uint32_t max_players{};
    std::uint32_t current_players{};
    std::u16string session_name;
    std::u16string password;
    std::vector<std::uint8_t> app_reserved;
    guid instance;
    guid application;
};

// Для статистики (DPN_CONNECTION_INFO).
struct link_stats
{
    std::uint32_t rtt_ms{};
    std::uint32_t retried{};
    std::uint32_t dropped{};
    std::uint32_t msgs_sent{};
    std::uint32_t msgs_received{};
    std::uint32_t bytes_sent{};
    std::uint32_t bytes_received{};
    // Внутреннее состояние надёжного уровня (для отладки).
    std::uint32_t next_recv{};
    std::uint32_t next_send{};
    std::uint32_t inflight{};
    std::uint32_t waiting{};
    std::uint32_t frames_received{};
    std::uint32_t last_recv_age_ms{};
    std::uint32_t holes_ahead{}; // сколько кадров впереди next_recv уже принято (за дырой)
};

// Обработчики зовутся из сетевого потока, по одному, в порядке прихода.
class server_handler
{
public:
    virtual ~server_handler() = default;
    // Запрос поиска: true -- ответить описанием сессии.
    virtual bool dp_enum_query(const address& from, const std::uint8_t* data, std::uint32_t size) = 0;
    // Новый игрок до создания: false -- отказ, reply уйдёт ему в ответе.
    virtual bool dp_indicate_connect(const address& from, std::string& reply) = 0;
    virtual void dp_create_player(std::uint32_t dpnid, const std::u16string& name, const std::uint8_t* data,
        std::uint32_t size) = 0;
    virtual void dp_destroy_player(std::uint32_t dpnid) = 0;
    virtual void dp_receive(std::uint32_t dpnid, const std::uint8_t* data, std::uint32_t size) = 0;
};

class client_handler
{
public:
    virtual ~client_handler() = default;
    virtual void dp_receive(const std::uint8_t* data, std::uint32_t size) = 0;
    // Сессия закончилась: сервер завершил её (data -- причина от игры) или связь потеряна.
    virtual void dp_terminate(hresult reason, const std::uint8_t* data, std::uint32_t size) = 0;
};

struct enum_result
{
    address from;
    app_desc desc;
};

class endpoint;

// Общий набор вызовов: dp8 (DirectPlay по UDP) и gns (GameNetworkingSockets, xrMPE) взаимозаменяемы.
class server_iface
{
public:
    virtual ~server_iface() = default;
    virtual hresult host(const app_desc& desc, std::uint16_t port, server_handler* handler) = 0;
    virtual void close() = 0;
    virtual hresult send_to(std::uint32_t dpnid, const void* data, std::uint32_t size, std::uint32_t flags) = 0;
    virtual hresult destroy_client(std::uint32_t dpnid, const void* reason, std::uint32_t size) = 0;
    virtual bool client_address(std::uint32_t dpnid, address& out) const = 0;
    virtual std::uint32_t send_queue(std::uint32_t dpnid) const = 0;
    virtual bool stats(std::uint32_t dpnid, link_stats& out) const = 0;
};

class client_iface
{
public:
    virtual ~client_iface() = default;
    virtual hresult bind(std::uint16_t port) = 0;
    virtual hresult enum_hosts(const address& to, const guid& application, const void* payload, std::uint32_t size,
        std::uint32_t count, std::uint32_t retry_ms, std::vector<enum_result>& out) = 0;
    virtual hresult connect(const address& to, const app_desc& wanted, const std::u16string& name, const void* data,
        std::uint32_t size, client_handler* handler, app_desc& session, std::string& reply) = 0;
    virtual hresult send(const void* data, std::uint32_t size, std::uint32_t flags) = 0;
    virtual void close() = 0;
    virtual std::uint32_t send_queue() const = 0;
    virtual bool stats(link_stats& out) const = 0;
    virtual bool server_address(address& out) const = 0;
};

class server : public server_iface
{
public:
    server();
    ~server() override;

    // Занять порт и начать принимать игроков. Порт занят -- ошибка, X-Ray берёт следующий.
    hresult host(const app_desc& desc, std::uint16_t port, server_handler* handler) override;
    void close() override;

    hresult send_to(std::uint32_t dpnid, const void* data, std::uint32_t size, std::uint32_t flags) override;
    // Выгнать игрока: он получит TERMINATE_SESSION с reason.
    hresult destroy_client(std::uint32_t dpnid, const void* reason, std::uint32_t size) override;
    bool client_address(std::uint32_t dpnid, address& out) const override;
    // Сообщений в очереди, ещё не ушедших в сеть.
    std::uint32_t send_queue(std::uint32_t dpnid) const override;
    bool stats(std::uint32_t dpnid, link_stats& out) const override;

private:
    std::unique_ptr<endpoint> m;
};

class client : public client_iface
{
public:
    client();
    ~client() override;

    // Свой порт: и поиск, и подключение идут с него.
    hresult bind(std::uint16_t port) override;

    // Поиск по адресу: ждёт первого ответа (и немного после) либо count * retry_ms.
    hresult enum_hosts(const address& to, const guid& application, const void* payload, std::uint32_t size,
        std::uint32_t count, std::uint32_t retry_ms, std::vector<enum_result>& out) override;

    // Подключение целиком, с ожиданием. wanted: application, instance (или пустой), password.
    hresult connect(const address& to, const app_desc& wanted, const std::u16string& name, const void* data,
        std::uint32_t size, client_handler* handler, app_desc& session, std::string& reply) override;

    hresult send(const void* data, std::uint32_t size, std::uint32_t flags) override;
    void close() override;

    std::uint32_t send_queue() const override;
    bool stats(link_stats& out) const override;
    bool server_address(address& out) const override;

private:
    std::unique_ptr<endpoint> m;
};
} // namespace dp8
