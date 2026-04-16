#pragma once

#include <string>

/** Path next to buy outcome CSV: `foo.csv` → `foo.llm_memory.json`. */
std::string llm_memory_path_from_csv(const std::string& buy_outcome_csv_path);

/**
 * Append one resolved BUY: your prior reasoning + whether buying YES was correct.
 * Thread-safe vs load_buy_memory_for_prompt.
 */
void append_buy_memory_entry(const std::string& path, std::string question,
                             std::string thought, bool yes_outcome_won);

/**
 * Text block to prepend to the user prompt (most recent entries first in display).
 * Returns empty if path empty or file missing / invalid.
 */
std::string load_buy_memory_for_prompt(const std::string& path);
