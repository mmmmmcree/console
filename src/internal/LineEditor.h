#pragma once

#include <console/declarations/enums.h>
#include <console/declarations/structs.h>

#include "internal/StringRing.h"

#include <cstddef>
#include <functional>
#include <memory_resource>
#include <optional>
#include <string>
#include <string_view>

namespace lcf::console::details {

struct LineEditorState
{
    std::size_t m_max_input_bytes = 0;
    std::pmr::string m_input;
    std::pmr::string m_draft;
    std::size_t m_cursor = 0;
    StringRing m_history;
    std::optional<std::size_t> m_history_cursor {};
};

class LineEditor
{
public:
    using completion_callback_t = std::function<std::string(std::string_view)>;
public:
    static StorageRequirements storage_requirements(std::size_t max_input_bytes, std::size_t history_capacity) noexcept;
public:
    LineEditor(std::pmr::memory_resource * resource_p, std::size_t max_input_bytes, std::size_t history_capacity);
public:
    void feedText(std::string_view utf8_text) noexcept;
    void setText(std::string_view utf8_text) noexcept;
    void clear() noexcept;
    void pushHistory(std::string_view line) noexcept;
    void feedKey(EditKey key, const completion_callback_t & completer) noexcept;

    std::string_view getInputView() const noexcept { return m_state.m_input; }
    std::size_t getHistoryCount() const noexcept { return m_state.m_history.size(); }
    InputState copyState() const;
private:
    LineEditorState m_state;
};

} // namespace lcf::console::details
