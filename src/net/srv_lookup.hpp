#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ss {

/// Where "_minecraft._tcp.<host>" points, as vanilla asks for addresses without a port.
/// Answers are remembered for the run. Returns false when there is no such record.
bool lookup_minecraft_srv(const std::string& host, std::string& out_host, uint16_t& out_port);

/// DNS message helpers, separate so tests can feed them bytes.
std::vector<uint8_t> build_srv_query(uint16_t id, const std::string& name);
bool parse_srv_answer(const uint8_t* msg, size_t len, uint16_t id, std::string& out_host, uint16_t& out_port);

}  // namespace ss
