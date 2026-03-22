#pragma once

#include <string>

/** If LOCAL_LLM_URL targets local Ollama (127.0.0.1:11434 or localhost:11434), ensure
 *  the server responds; otherwise spawn `ollama serve` (unless disabled via env).
 *  No-op when URL is remote or a non-default port. */
void ensure_local_ollama_running(const std::string& local_llm_url);
