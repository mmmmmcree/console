#pragma once

#include <console/declarations/enums.h>
#include <console/declarations/structs.h>

#include "internal/StringRing.h"

#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lcf::console::details {

class LineEditor
{
public:
    [[nodiscard]] static StorageRequirements getStorageRequirements(std::size_t max_input_bytes, std::size_t history_capacity) noexcept;
public:
    LineEditor(std::pmr::memory_resource & resource, std::size_t max_input_bytes, std::size_t history_capacity);
public:
    void feedText(std::string_view utf8_text) noexcept;
    void setText(std::string_view utf8_text) noexcept;
    void setCursor(std::size_t cursor_byte_offset) noexcept;
    void replaceRange(std::size_t begin_byte, std::size_t end_byte, std::string_view replacement) noexcept;
    void clear() noexcept;
    void pushHistory(std::string_view line) noexcept;
    void applyAction(EditAction action) noexcept;

    [[nodiscard]] std::string_view getInputView() const noexcept { return m_input; }
    [[nodiscard]] std::size_t getCursorByteOffset() const noexcept { return m_cursor; }
    [[nodiscard]] std::size_t getHistoryCount() const noexcept { return m_history.size(); }
    [[nodiscard]] std::uint64_t getHistoryRevision() const noexcept { return m_history_revision; }
    [[nodiscard]] HistoryBufferCapacity getHistoryBufferCapacity() const noexcept { return m_history.getCapacity(); }
    void copyHistorySnapshot(std::pmr::vector<char> & text_out, std::pmr::vector<std::string_view> & entries_out) const
    { m_history.copySnapshot(text_out, entries_out); }
    [[nodiscard]] InputState copyState(std::string_view prompt) const;
private:
    void assignInputText(std::string_view text) noexcept;
    void eraseRange(std::size_t first, std::size_t last) noexcept;
    void selectPreviousHistoryEntry() noexcept;
    void selectNextHistoryEntry() noexcept;
private:
    std::size_t m_max_input_bytes = 0;
    std::pmr::string m_input;
    std::pmr::string m_draft;
    std::size_t m_cursor = 0;
    StringRing m_history;
    std::uint64_t m_history_revision = 0;
    std::optional<std::size_t> m_history_index {};
};

} // namespace lcf::console::details
