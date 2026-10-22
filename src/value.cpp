#include "internal.hpp"

#include <cmath>
#include <limits>

namespace plainroot::state::detail {

bool valid_utf8(std::string_view text) noexcept {
  const auto* bytes = reinterpret_cast<const unsigned char*>(text.data());
  size_t index = 0;
  while (index < text.size()) {
    const unsigned char first = bytes[index];
    if (first <= 0x7f) {
      ++index;
      continue;
    }

    uint32_t codepoint = 0;
    size_t continuation_count = 0;
    if (first >= 0xc2 && first <= 0xdf) {
      codepoint = first & 0x1f;
      continuation_count = 1;
    } else if (first >= 0xe0 && first <= 0xef) {
      codepoint = first & 0x0f;
      continuation_count = 2;
    } else if (first >= 0xf0 && first <= 0xf4) {
      codepoint = first & 0x07;
      continuation_count = 3;
    } else {
      return false;
    }

    if (continuation_count > text.size() - index - 1) return false;
    for (size_t offset = 1; offset <= continuation_count; ++offset) {
      const unsigned char continuation = bytes[index + offset];
      if ((continuation & 0xc0) != 0x80) return false;
      codepoint = (codepoint << 6) | (continuation & 0x3f);
    }

    if ((continuation_count == 1 && codepoint < 0x80) ||
        (continuation_count == 2 && codepoint < 0x800) ||
        (continuation_count == 3 && codepoint < 0x10000) ||
        (codepoint >= 0xd800 && codepoint <= 0xdfff) ||
        codepoint > 0x10ffff)
      return false;
    index += continuation_count + 1;
  }
  return true;
}

bool valid_value_type(plainroot_state_value_type_v1 type) noexcept {
  return type >= PLAINROOT_STATE_VALUE_BOOL &&
         type <= PLAINROOT_STATE_VALUE_TEXT;
}

bool equal_cell(const Cell& left, const Cell& right) noexcept {
  return left == right;
}

bool snapshot_fits(const SnapshotData& snapshot, uint64_t maximum) noexcept {
  constexpr uint64_t cell_size = sizeof(Cell);
  const uint64_t value_count = snapshot.values.size();
  if (value_count > std::numeric_limits<uint64_t>::max() / cell_size)
    return false;
  uint64_t size = value_count * cell_size;
  for (const Cell& value : snapshot.values) {
    if (const auto* text = std::get_if<std::string>(&value)) {
      if (text->size() > maximum || size > maximum - text->size())
        return false;
      size += text->size();
    }
  }
  return size <= maximum;
}

bool transaction_fits_with(const TransactionData& transaction,
                           uint32_t replacement_index,
                           const Cell& replacement,
                           uint64_t maximum) noexcept {
  constexpr uint64_t cell_size = sizeof(Cell);
  const uint64_t value_count = transaction.base->values.size();
  if (value_count > std::numeric_limits<uint64_t>::max() / cell_size)
    return false;
  uint64_t size = value_count * cell_size;
  if (size > maximum) return false;

  for (size_t index = 0; index < transaction.base->values.size(); ++index) {
    const Cell* cell = nullptr;
    if (index == replacement_index) {
      cell = &replacement;
    } else if (transaction.edits[index]) {
      cell = &*transaction.edits[index];
    } else {
      cell = &transaction.base->values[index];
    }
    if (const auto* text = std::get_if<std::string>(cell)) {
      if (text->size() > maximum || size > maximum - text->size())
        return false;
      size += text->size();
    }
  }
  return true;
}

plainroot_state_result_v1 validate_key(
    const Schema& schema, plainroot_state_key_v1 key) noexcept {
  if (key.schema_id != schema.id) return PLAINROOT_STATE_WRONG_SCHEMA;
  if (key.index >= schema.keys.size()) return PLAINROOT_STATE_INVALID_KEY;
  if (key.type != schema.keys[key.index].type)
    return PLAINROOT_STATE_TYPE_MISMATCH;
  return PLAINROOT_STATE_OK;
}

plainroot_state_result_v1 make_cell(
    const plainroot_state_value_v1& input, uint32_t maximum_text_bytes,
    Cell& output) {
  switch (input.type) {
    case PLAINROOT_STATE_VALUE_BOOL:
      if (input.as.boolean > 1) return PLAINROOT_STATE_INVALID_ARGUMENT;
      output = input.as.boolean != 0;
      return PLAINROOT_STATE_OK;
    case PLAINROOT_STATE_VALUE_I64:
      output = input.as.i64;
      return PLAINROOT_STATE_OK;
    case PLAINROOT_STATE_VALUE_U64:
      output = input.as.u64;
      return PLAINROOT_STATE_OK;
    case PLAINROOT_STATE_VALUE_F64:
      if (!std::isfinite(input.as.f64))
        return PLAINROOT_STATE_NON_FINITE_NUMBER;
      output = input.as.f64 == 0.0 ? 0.0 : input.as.f64;
      return PLAINROOT_STATE_OK;
    case PLAINROOT_STATE_VALUE_TEXT: {
      if (input.as.text.size > maximum_text_bytes)
        return PLAINROOT_STATE_LIMIT_EXCEEDED;
      if (input.as.text.size != 0 && input.as.text.data == nullptr)
        return PLAINROOT_STATE_INVALID_ARGUMENT;
      const std::string_view text = input.as.text.size == 0
          ? std::string_view{}
          : std::string_view(input.as.text.data, input.as.text.size);
      if (!valid_utf8(text)) return PLAINROOT_STATE_INVALID_UTF8;
      output = std::string(text);
      return PLAINROOT_STATE_OK;
    }
    default:
      return PLAINROOT_STATE_TYPE_MISMATCH;
  }
}

void write_value(const Cell& cell, plainroot_state_value_v1& output) noexcept {
  const uint32_t struct_size = output.struct_size;
  output = {};
  output.struct_size = struct_size;
  if (const auto* value = std::get_if<bool>(&cell)) {
    output.type = PLAINROOT_STATE_VALUE_BOOL;
    output.as.boolean = *value ? 1 : 0;
  } else if (const auto* value = std::get_if<int64_t>(&cell)) {
    output.type = PLAINROOT_STATE_VALUE_I64;
    output.as.i64 = *value;
  } else if (const auto* value = std::get_if<uint64_t>(&cell)) {
    output.type = PLAINROOT_STATE_VALUE_U64;
    output.as.u64 = *value;
  } else if (const auto* value = std::get_if<double>(&cell)) {
    output.type = PLAINROOT_STATE_VALUE_F64;
    output.as.f64 = *value;
  } else if (const auto* value = std::get_if<std::string>(&cell)) {
    output.type = PLAINROOT_STATE_VALUE_TEXT;
    output.as.text.data = value->data();
    output.as.text.size = value->size();
  }
}

}  // namespace plainroot::state::detail
