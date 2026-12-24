#pragma once

// GameNetworkingSockets (Valve) без Steam: транспорт xrMPE (кооператив для Зова Припяти).
//
// Тот же набор вызовов, что у dp8::server / dp8::client, поэтому IPureServer / IPureClient (xrNetServer/empty)
// работают с любым из двух. Формат провода -- как у xrMPE 0.9 (разобран по xrNetServer.dll):
//   * подключение по IP:порт (по умолчанию 5446), соединения GNS без сертификатов (IP_AllowWithoutAuth);
//   * клиент сразу шлёт надёжным сообщением HANDSHAKE (104 байта: magic 0x13272591, pid, имя[32], пароль[32],
//     имя компьютера[32]) и повторяет его каждые 2 с, пока не придёт описание игры;
//   * сервер отвечает описанием игры (737 байт, надёжно) и создаёт игрока; после этого в обе стороны идут
//     обычные пакеты X-Ray (MultipacketSender / Receiver), по одному на сообщение GNS;
//   * отказ -- закрытие соединения с кодом: 1000 общий, 1004 бан, 1008 неверный пароль, 1012 мест нет (наш код,
//     у xrMPE мест нет -- «Session full» приходит текстом причины).

#include "dp8.h"

namespace gns
{
constexpr std::uint32_t HANDSHAKE_MAGIC = 0x13272591;
constexpr std::uint32_t HANDSHAKE_SIZE = 104;
constexpr std::uint32_t DESCRIPTION_SIZE = 737;
constexpr int END_GENERIC = 1000;
constexpr int END_BANNED = 1004;
constexpr int END_PASSWORD = 1008;
constexpr int END_FULL = 1012;

#pragma pack(push, 1)
struct handshake
{
    std::uint32_t magic;
    std::uint32_t pid;
    char name[32];
    char pass[32];
    char computer[32];
};
#pragma pack(pop)
static_assert(sizeof(handshake) == HANDSHAKE_SIZE, "handshake xrMPE = 104 bytes");

// Сборщик данных игрока для dp_create_player: движок ждёт свою структуру (SClientConnectData), её собирает NET_Server.
using connect_data_builder = std::vector<std::uint8_t> (*)(const handshake&);

struct server_impl;
struct client_impl;

class server : public dp8::server_iface
{
public:
    server();
    ~server() override;
    void set_connect_data_builder(connect_data_builder b);

    dp8::hresult host(const dp8::app_desc& desc, std::uint16_t port, dp8::server_handler* handler) override;
    void close() override;
    dp8::hresult send_to(std::uint32_t dpnid, const void* data, std::uint32_t size, std::uint32_t flags) override;
    dp8::hresult destroy_client(std::uint32_t dpnid, const void* reason, std::uint32_t size) override;
    bool client_address(std::uint32_t dpnid, dp8::address& out) const override;
    std::uint32_t send_queue(std::uint32_t dpnid) const override;
    bool stats(std::uint32_t dpnid, dp8::link_stats& out) const override;

private:
    server_impl* m;
};

class client : public dp8::client_iface
{
public:
    client();
    ~client() override;

    dp8::hresult bind(std::uint16_t port) override;
    dp8::hresult enum_hosts(const dp8::address& to, const dp8::guid& application, const void* payload,
        std::uint32_t size, std::uint32_t count, std::uint32_t retry_ms,
        std::vector<dp8::enum_result>& out) override;
    dp8::hresult connect(const dp8::address& to, const dp8::app_desc& wanted, const std::u16string& name,
        const void* data, std::uint32_t size, dp8::client_handler* handler, dp8::app_desc& session,
        std::string& reply) override;
    dp8::hresult send(const void* data, std::uint32_t size, std::uint32_t flags) override;
    void close() override;
    std::uint32_t send_queue() const override;
    bool stats(dp8::link_stats& out) const override;
    bool server_address(dp8::address& out) const override;

    // Данные для рукопожатия: имя, пароль, pid (connect() берёт их отсюда, если заданы).
    void set_identity(const char* name, const char* pass, std::uint32_t pid);

private:
    client_impl* m;
};
} // namespace gns
