#pragma once
#include "common.hpp"
#include <functional>

namespace perfcat {
constexpr size_t raw_block_max_bytes = 1024 * 1024;
class RawBlockStore {
  fs::path directory_;
  std::string record_id_;
public:
  RawBlockStore(fs::path directory, std::string record_id);
  // Sequences start at 1; genesis previous_hash is empty. Publication never
  // overwrites a block. Caller commits descriptor + watermark in one DB txn.
  json append(uint64_t sequence, const json& sample, const std::string& previous_hash);
};
using RawBlockVisitor = std::function<void(const json& descriptor, const json& sample)>;
// Verifies the complete confirmed chain against its committed final hash before
// invoking any callback. A disk-backed digest spool keeps memory bounded and
// ensures the second pass cannot silently substitute a changed block. Tail
// blocks are counted as unconfirmed orphans, never emitted or deleted. The
// diagnostic orphan list is capped at 128; orphan_count retains the full count.
json verify_prefix(const fs::path& directory, const std::string& record_id,
                   uint64_t confirmed_sequence, const std::string& confirmed_hash,
                   const RawBlockVisitor& visitor = {});
}
