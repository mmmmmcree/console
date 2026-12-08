#pragma once

#include <console/declarations/enums.h>
#include <console/declarations/structs.h>

#include "internal/StringRing.h"

#include <cstddef>
#include <memory_resource>
#include <optional>
#include <string>
#include <string_view>

namespace lcf::console::details {

class LineEditor
{
public:
    [[nodiscard]] static StorageRequirements storage_requirements(std::size_t max_input_bytes, std::size_t history_capacity) noexcept;
public:
    LineEditor(std::pmr::memory_resource & resource, std::size_t max_input_bytes, std::size_t history_capacity);
public:
    void feedText(std::string_view utf8_text) noexcept;
    void setText(std::string_view utf8_text) noexcept;
    void clear() noexcept;
    void pushHistory(std::string_view line) noexcept;
    void feedKey(EditKey key) noexcept;

    [[nodiscard]] std::string_view getInputView() const noexcept { return m_input; }
    [[nodiscard]] std::size_t getHistoryCount() const noexcept { return m_history.size(); }
    [[nodiscard]] InputState copyState() const;
private:
    void assignBuffer(std::string_view text) noexcept;
    void eraseBeforeCursor() noexcept;
    void eraseAtCursor() noexcept;
    void stepHistoryOlder() noexcept;
    void stepHistoryNewer() noexcept;
    void commitCurrentInput() noexcept;
private:
    std::size_t m_max_input_bytes = 0;
    std::pmr::string m_input;
    std::pmr::string m_draft;
    std::size_t m_cursor = 0;
    StringRing m_history;
    std::optional<std::size_t> m_history_cursor {};
};

} // namespace lcf::console::details
