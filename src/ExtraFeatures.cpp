// Copyright (c) Robin E.R. Davies
//
// Permission is hereby granted, free of charge, to any person obtaining a copy of
// this software and associated documentation files (the "Software"), to deal in
// the Software without restriction, including without limitation the rights to
// use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of
// the Software, and to permit persons to whom the Software is furnished to do so,
// subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
// FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
// COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
// IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
// CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

#include "ExtraFeatures.hpp"
#include "PiPedalConfiguration.hpp"
#include "WebServer.hpp"
#include "json.hpp"
#include "ss.hpp"
#include "Lv2Log.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <poll.h>
#include <set>
#include <signal.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <vector>

using namespace pipedal;
namespace fs = std::filesystem;

namespace {

std::mutex gAiMutex;

struct ProcessResult {
    int exitCode = -1;
    bool timedOut = false;
    std::string output;
    std::string error;
};

std::string Trim(const std::string& value) {
    size_t start = 0;
    while (start < value.size() && std::isspace(static_cast<unsigned char>(value[start]))) ++start;
    size_t end = value.size();
    while (end > start && std::isspace(static_cast<unsigned char>(value[end - 1]))) --end;
    return value.substr(start, end - start);
}

std::vector<std::string> SplitLines(const std::string& text) {
    std::vector<std::string> lines;
    std::string line;
    std::istringstream stream(text);
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }
    return lines;
}

std::string LastLine(const std::string& text) {
    auto lines = SplitLines(text);
    for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
        std::string line = Trim(*it);
        if (!line.empty()) return line;
    }
    return "";
}

std::string TimeString(const char* format) {
    time_t now = time(nullptr);
    struct tm localTime {};
    localtime_r(&now, &localTime);
    char buffer[64];
    strftime(buffer, sizeof(buffer), format, &localTime);
    return std::string(buffer);
}

ProcessResult RunProcess(const std::vector<std::string>& args, const std::string& cwd, int timeoutSeconds,
    const std::vector<std::pair<std::string, std::string>>& environment = {}) {
    if (args.empty()) throw std::runtime_error("Unexpected empty command.");
    int outPipe[2] = {-1, -1};
    int errPipe[2] = {-1, -1};
    if (pipe(outPipe) != 0) throw std::runtime_error("Unable to create stdout pipe.");
    if (pipe(errPipe) != 0) {
        close(outPipe[0]);
        close(outPipe[1]);
        throw std::runtime_error("Unable to create stderr pipe.");
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(outPipe[0]); close(outPipe[1]);
        close(errPipe[0]); close(errPipe[1]);
        throw std::runtime_error("Unable to fork process.");
    }
    if (pid == 0) {
        close(outPipe[0]);
        close(errPipe[0]);
        if (!cwd.empty() && chdir(cwd.c_str()) != 0) {
            dprintf(STDERR_FILENO, "Unable to change directory to %s.", cwd.c_str());
            _exit(126);
        }
        dup2(outPipe[1], STDOUT_FILENO);
        dup2(errPipe[1], STDERR_FILENO);
        close(outPipe[1]);
        close(errPipe[1]);
        for (const auto& entry : environment) {
            setenv(entry.first.c_str(), entry.second.c_str(), 1);
        }
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& arg : args) argv.push_back(const_cast<char*>(arg.c_str()));
        argv.push_back(nullptr);
        execvp(argv[0], argv.data());
        dprintf(STDERR_FILENO, "Unable to execute %s.", args[0].c_str());
        _exit(127);
    }

    close(outPipe[1]);
    close(errPipe[1]);
    fcntl(outPipe[0], F_SETFL, fcntl(outPipe[0], F_GETFL, 0) | O_NONBLOCK);
    fcntl(errPipe[0], F_SETFL, fcntl(errPipe[0], F_GETFL, 0) | O_NONBLOCK);

    ProcessResult result;
    bool outOpen = true;
    bool errOpen = true;
    bool exited = false;
    bool killed = false;
    int status = 0;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeoutSeconds);
    char buffer[4096];

    while (outOpen || errOpen || !exited) {
        int pollTimeout = 100;
        if (!exited && !killed) {
            auto now = std::chrono::steady_clock::now();
            if (now >= deadline) {
                kill(pid, SIGKILL);
                killed = true;
                result.timedOut = true;
            } else {
                auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
                if (remaining < pollTimeout) pollTimeout = static_cast<int>(std::max<long long>(0, remaining));
            }
        }
        struct pollfd fds[2];
        fds[0].fd = outOpen ? outPipe[0] : -1;
        fds[0].events = POLLIN;
        fds[0].revents = 0;
        fds[1].fd = errOpen ? errPipe[0] : -1;
        fds[1].events = POLLIN;
        fds[1].revents = 0;
        int pollResult = poll(fds, 2, pollTimeout);
        if (pollResult < 0 && errno != EINTR) {
            if (!exited) {
                kill(pid, SIGKILL);
                killed = true;
            }
            throw std::runtime_error(SS("Process polling failed: " << strerror(errno)));
        }
        for (int i = 0; i < 2; ++i) {
            if (fds[i].fd < 0 || (fds[i].revents & (POLLIN | POLLHUP | POLLERR)) == 0) continue;
            bool& open = i == 0 ? outOpen : errOpen;
            std::string& target = i == 0 ? result.output : result.error;
            while (open) {
                ssize_t count = read(fds[i].fd, buffer, sizeof(buffer));
                if (count > 0) {
                    target.append(buffer, static_cast<size_t>(count));
                } else if (count == 0) {
                    open = false;
                } else if (errno == EINTR) {
                    continue;
                } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    break;
                } else {
                    open = false;
                }
            }
        }
        if (!exited) {
            pid_t waited = waitpid(pid, &status, WNOHANG);
            if (waited == pid) {
                exited = true;
            } else if (waited < 0 && errno != EINTR) {
                exited = true;
            }
        }
    }
    close(outPipe[0]);
    close(errPipe[0]);
    if (!exited) {
        waitpid(pid, &status, 0);
    }
    if (WIFEXITED(status)) {
        result.exitCode = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        result.exitCode = 128 + WTERMSIG(status);
    }
    if (result.timedOut) {
        Lv2Log::warning("ExtraFeatures: process '%s' timed out after %d seconds.", args[0].c_str(), timeoutSeconds);
    } else if (result.exitCode != 0) {
        Lv2Log::warning("ExtraFeatures: process '%s' failed (exit code %d).", args[0].c_str(), result.exitCode);
    }
    return result;
}

std::string FindSystemCommand(const char* name, const std::string& preferredPath) {
    if (fs::exists(preferredPath)) return preferredPath;
    return name;
}

std::string MakeErrorJson(const std::string& message) {
    std::ostringstream stream;
    json_writer writer(stream);
    writer.start_object();
    writer.write_member("ok", false);
    writer.write_member("error", message);
    writer.end_object();
    return stream.str();
}

// ---------- JSON models ----------

class AiHistoryItem {
public:
    std::string role_;
    std::string content_;
    DECLARE_JSON_MAP(AiHistoryItem);
};
JSON_MAP_BEGIN(AiHistoryItem)
JSON_MAP_REFERENCE(AiHistoryItem, role)
JSON_MAP_REFERENCE(AiHistoryItem, content)
JSON_MAP_END()

class AiChatRequest {
public:
    std::string question_;
    std::string chat_id_;
    std::vector<AiHistoryItem> history_;
    DECLARE_JSON_MAP(AiChatRequest);
};
JSON_MAP_BEGIN(AiChatRequest)
JSON_MAP_REFERENCE(AiChatRequest, question)
JSON_MAP_REFERENCE(AiChatRequest, chat_id)
JSON_MAP_REFERENCE(AiChatRequest, history)
JSON_MAP_END()

class AiChatMessage {
public:
    std::string role_;
    std::string content_;
    std::string meta_;
    std::vector<std::string> traza_;
    DECLARE_JSON_MAP(AiChatMessage);
};
JSON_MAP_BEGIN(AiChatMessage)
JSON_MAP_REFERENCE(AiChatMessage, role)
JSON_MAP_REFERENCE(AiChatMessage, content)
JSON_MAP_REFERENCE(AiChatMessage, meta)
JSON_MAP_REFERENCE(AiChatMessage, traza)
JSON_MAP_END()

class AiChat {
public:
    std::string id_;
    std::string title_;
    std::string created_;
    std::string updated_;
    std::vector<AiChatMessage> messages_;
    DECLARE_JSON_MAP(AiChat);
};
JSON_MAP_BEGIN(AiChat)
JSON_MAP_REFERENCE(AiChat, id)
JSON_MAP_REFERENCE(AiChat, title)
JSON_MAP_REFERENCE(AiChat, created)
JSON_MAP_REFERENCE(AiChat, updated)
JSON_MAP_REFERENCE(AiChat, messages)
JSON_MAP_END()

class AiChatSummary {
public:
    std::string id_;
    std::string title_;
    std::string updated_;
    int n_ = 0;
    DECLARE_JSON_MAP(AiChatSummary);
};
JSON_MAP_BEGIN(AiChatSummary)
JSON_MAP_REFERENCE(AiChatSummary, id)
JSON_MAP_REFERENCE(AiChatSummary, title)
JSON_MAP_REFERENCE(AiChatSummary, updated)
JSON_MAP_REFERENCE(AiChatSummary, n)
JSON_MAP_END()

class AiChatResponse {
public:
    std::string answer_;
    std::string meta_;
    std::string chat_id_;
    std::string error_;
    DECLARE_JSON_MAP(AiChatResponse);
};
JSON_MAP_BEGIN(AiChatResponse)
JSON_MAP_REFERENCE(AiChatResponse, answer)
JSON_MAP_REFERENCE(AiChatResponse, meta)
JSON_MAP_REFERENCE(AiChatResponse, chat_id)
JSON_MAP_REFERENCE(AiChatResponse, error)
JSON_MAP_END()

class AgentEventPart {
public:
    std::string type_;
    std::string text_;
    DECLARE_JSON_MAP(AgentEventPart);
};
JSON_MAP_BEGIN(AgentEventPart)
JSON_MAP_REFERENCE(AgentEventPart, type)
JSON_MAP_REFERENCE(AgentEventPart, text)
JSON_MAP_END()

class AgentEvent {
public:
    std::string type_;
    std::optional<AgentEventPart> part_;
    DECLARE_JSON_MAP(AgentEvent);
};
JSON_MAP_BEGIN(AgentEvent)
JSON_MAP_REFERENCE(AgentEvent, type)
JSON_MAP_REFERENCE(AgentEvent, part)
JSON_MAP_END()

class YtDlpEntry {
public:
    std::string id_;
    std::string title_;
    std::string uploader_;
    std::string channel_;
    std::optional<double> duration_;
    DECLARE_JSON_MAP(YtDlpEntry);
};
JSON_MAP_BEGIN(YtDlpEntry)
JSON_MAP_REFERENCE(YtDlpEntry, id)
JSON_MAP_REFERENCE(YtDlpEntry, title)
JSON_MAP_REFERENCE(YtDlpEntry, uploader)
JSON_MAP_REFERENCE(YtDlpEntry, channel)
JSON_MAP_REFERENCE(YtDlpEntry, duration)
JSON_MAP_END()

class YtDlpSearch {
public:
    std::vector<YtDlpEntry> entries_;
    DECLARE_JSON_MAP(YtDlpSearch);
};
JSON_MAP_BEGIN(YtDlpSearch)
JSON_MAP_REFERENCE(YtDlpSearch, entries)
JSON_MAP_END()

class YtSearchResult {
public:
    std::string id_;
    std::string title_;
    std::string canal_;
    int dur_ = 0;
    DECLARE_JSON_MAP(YtSearchResult);
};
JSON_MAP_BEGIN(YtSearchResult)
JSON_MAP_REFERENCE(YtSearchResult, id)
JSON_MAP_REFERENCE(YtSearchResult, title)
JSON_MAP_REFERENCE(YtSearchResult, canal)
JSON_MAP_REFERENCE(YtSearchResult, dur)
JSON_MAP_END()

class YtSearchResponse {
public:
    std::vector<YtSearchResult> results_;
    DECLARE_JSON_MAP(YtSearchResponse);
};
JSON_MAP_BEGIN(YtSearchResponse)
JSON_MAP_REFERENCE(YtSearchResponse, results)
JSON_MAP_END()

class YtDownloadResponse {
public:
    std::string file_;
    std::string name_;
    DECLARE_JSON_MAP(YtDownloadResponse);
};
JSON_MAP_BEGIN(YtDownloadResponse)
JSON_MAP_REFERENCE(YtDownloadResponse, file)
JSON_MAP_REFERENCE(YtDownloadResponse, name)
JSON_MAP_END()

class UsbWifiNetwork {
public:
    std::string ssid_;
    int signal_ = 0;
    std::string security_;
    bool saved_ = false;
    DECLARE_JSON_MAP(UsbWifiNetwork);
};
JSON_MAP_BEGIN(UsbWifiNetwork)
JSON_MAP_REFERENCE(UsbWifiNetwork, ssid)
JSON_MAP_REFERENCE(UsbWifiNetwork, signal)
JSON_MAP_REFERENCE(UsbWifiNetwork, security)
JSON_MAP_REFERENCE(UsbWifiNetwork, saved)
JSON_MAP_END()

class UsbWifiNetworksResponse {
public:
    std::string device_;
    bool present_ = false;
    std::string connected_;
    std::vector<std::string> saved_;
    std::vector<UsbWifiNetwork> networks_;
    DECLARE_JSON_MAP(UsbWifiNetworksResponse);
};
JSON_MAP_BEGIN(UsbWifiNetworksResponse)
JSON_MAP_REFERENCE(UsbWifiNetworksResponse, device)
JSON_MAP_REFERENCE(UsbWifiNetworksResponse, present)
JSON_MAP_REFERENCE(UsbWifiNetworksResponse, connected)
JSON_MAP_REFERENCE(UsbWifiNetworksResponse, saved)
JSON_MAP_REFERENCE(UsbWifiNetworksResponse, networks)
JSON_MAP_END()

class UsbWifiAddRequest {
public:
    std::string ssid_;
    std::string password_;
    bool hidden_ = false;
    DECLARE_JSON_MAP(UsbWifiAddRequest);
};
JSON_MAP_BEGIN(UsbWifiAddRequest)
JSON_MAP_REFERENCE(UsbWifiAddRequest, ssid)
JSON_MAP_REFERENCE(UsbWifiAddRequest, password)
JSON_MAP_REFERENCE(UsbWifiAddRequest, hidden)
JSON_MAP_END()

class UsbWifiRemoveRequest {
public:
    std::string ssid_;
    DECLARE_JSON_MAP(UsbWifiRemoveRequest);
};
JSON_MAP_BEGIN(UsbWifiRemoveRequest)
JSON_MAP_REFERENCE(UsbWifiRemoveRequest, ssid)
JSON_MAP_END()

class UsbWifiActionResult {
public:
    bool ok_ = true;
    bool connected_ = false;
    std::string error_;
    DECLARE_JSON_MAP(UsbWifiActionResult);
};
JSON_MAP_BEGIN(UsbWifiActionResult)
JSON_MAP_REFERENCE(UsbWifiActionResult, ok)
JSON_MAP_REFERENCE(UsbWifiActionResult, connected)
JSON_MAP_REFERENCE(UsbWifiActionResult, error)
JSON_MAP_END()

// ---------- AI chat ----------

std::string SanitizeChatId(const std::string& value) {
    std::string result;
    for (char c : value) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') result.push_back(c);
        if (result.size() >= 32) break;
    }
    return result;
}

fs::path ChatFilePath(const fs::path& directory, const std::string& id) {
    return directory / (id + ".json");
}

std::optional<AiChat> LoadChat(const fs::path& directory, const std::string& id) {
    fs::path path = ChatFilePath(directory, id);
    if (!fs::exists(path)) return std::nullopt;
    std::ifstream stream(path);
    if (!stream.is_open()) return std::nullopt;
    try {
        json_reader reader(stream);
        AiChat chat;
        reader.read(&chat);
        return chat;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

void SaveChat(const fs::path& directory, const AiChat& chat) {
    fs::create_directories(directory);
    std::ofstream stream(ChatFilePath(directory, chat.id_), std::ios::trunc);
    if (!stream.is_open()) throw std::runtime_error("No pude guardar el chat.");
    json_writer writer(stream, false);
    writer.write(chat);
}

std::string BuildAgentPrompt(const std::string& question, const std::vector<AiHistoryItem>& history) {
    std::vector<std::string> context;
    size_t start = history.size() > 4 ? history.size() - 4 : 0;
    for (size_t i = start; i < history.size(); ++i) {
        const auto& item = history[i];
        if (item.role_ != "user" && item.role_ != "assistant") continue;
        std::string text = Trim(item.content_);
        std::replace(text.begin(), text.end(), '\n', ' ');
        if (text.empty()) continue;
        if (text.size() > 300) text.resize(300);
        context.push_back(SS((item.role_ == "user" ? "Usuario" : "Tu respuesta anterior") << ": " << text));
    }
    if (context.empty()) return question;
    std::ostringstream stream;
    stream << "Contexto reciente de la conversación (referencia; puede estar resumido):\n";
    for (const auto& line : context) stream << line << "\n";
    stream << "\nPEDIDO ACTUAL: " << question;
    return stream.str();
}

std::vector<std::string> ExtractAgentText(const std::string& output) {
    std::vector<std::string> texts;
    for (const auto& rawLine : SplitLines(output)) {
        std::string line = Trim(rawLine);
        if (line.empty() || line.front() != '{') continue;
        try {
            std::istringstream stream(line);
            json_reader reader(stream);
            AgentEvent event;
            reader.read(&event);
            if (event.type_ == "text" && event.part_ && event.part_->type_ == "text") {
                std::string text = Trim(event.part_->text_);
                if (!text.empty() && (texts.empty() || texts.back() != text)) texts.push_back(text);
            }
        } catch (const std::exception&) {
            // OpenCode may emit non-JSON lines along with JSON events.
        }
    }
    return texts;
}

AiChatResponse HandleAiChat(const AiChatRequest& request, const PiPedalConfiguration& config) {
    AiChatResponse response;
    std::string question = Trim(request.question_);
    if (question.empty()) {
        response.error_ = "falta question";
        Lv2Log::warning("ExtraFeatures: AI chat rejected an empty question.");
        return response;
    }

    std::lock_guard<std::mutex> lock(gAiMutex);
    const std::string& command = config.GetAiAgentCommand();
    const std::string& agentDirectory = config.GetAiAgentDirectory();
    const fs::path chatsDirectory = config.GetAiChatsDirectory();

    std::string answer;
    std::string meta;
    auto start = std::chrono::steady_clock::now();
    if (command.find('/') != std::string::npos && !fs::exists(command)) {
        Lv2Log::error("ExtraFeatures: AI agent not found at '%s'.", command.c_str());
        answer = "⚠️ El agente no está instalado en esta Pi.";
        meta = "🤖 sin agente";
    } else if (!agentDirectory.empty() && !fs::exists(agentDirectory)) {
        answer = "⚠️ No pude invocar al agente: no existe el directorio del agente.";
        meta = "🤖 agente · error";
    } else {
        std::string prompt = BuildAgentPrompt(question, request.history_);
        try {
            ProcessResult result = RunProcess(
                {command, "run", "--standalone", "--agent", config.GetAiAgentName(), "--auto", "--format", "json", prompt},
                agentDirectory, 300, {{"HOME", config.GetAiAgentHome()}});
            double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            std::ostringstream metaStream;
            metaStream << "🤖 agente · " << std::fixed << std::setprecision(1) << elapsed << "s";
            if (result.timedOut) {
                Lv2Log::error("ExtraFeatures: AI agent timed out after %.1fs.", elapsed);
                answer = "⏱ La tarea tardó demasiado y la corté. Probá con un pedido más acotado.";
                meta = "🤖 agente · timeout";
            } else if (result.exitCode != 0 && Trim(result.output).empty()) {
                std::string detail = Trim(result.error);
                if (detail.empty()) detail = "error desconocido";
                if (detail.size() > 500) detail.resize(500);
                Lv2Log::error("ExtraFeatures: AI agent failed (exit code %d): %s", result.exitCode, detail.c_str());
                answer = "⚠️ El agente no pudo completar: " + detail;
                meta = "🤖 agente · error";
            } else {
                auto texts = ExtractAgentText(result.output);
                if (!texts.empty()) {
                    size_t startText = texts.size() > 4 ? texts.size() - 4 : 0;
                    std::ostringstream combined;
                    for (size_t i = startText; i < texts.size(); ++i) {
                        if (i != startText) combined << "\n\n";
                        combined << texts[i];
                    }
                    answer = combined.str();
                } else {
                    std::string raw = Trim(result.output);
                    if (raw.size() > 1500) raw.resize(1500);
                    answer = raw.empty() ? "⚠️ El agente no devolvió texto." : raw;
                }
                meta = metaStream.str();
            }
        } catch (const std::exception& error) {
            Lv2Log::error("ExtraFeatures: unable to run AI agent: %s", error.what());
            answer = SS("⚠️ No pude invocar al agente: " << error.what());
            meta = "🤖 agente · error";
        }
    }

    try {
        std::string chatId = SanitizeChatId(request.chat_id_);
        if (chatId.empty()) chatId = TimeString("%Y%m%d-%H%M%S");
        AiChat chat;
        auto existing = LoadChat(chatsDirectory, chatId);
        if (existing) {
            chat = *existing;
        } else {
            chat.id_ = chatId;
            chat.created_ = TimeString("%Y-%m-%d %H:%M");
        }
        chat.id_ = chatId;
        if (chat.title_.empty()) {
            std::string title = question.size() > 40 ? question.substr(0, 40) : question;
            chat.title_ = title.empty() ? "(sin titulo)" : title;
        }
        chat.updated_ = TimeString("%Y-%m-%d %H:%M");
        AiChatMessage userMessage;
        userMessage.role_ = "user";
        userMessage.content_ = question;
        AiChatMessage assistantMessage;
        assistantMessage.role_ = "assistant";
        assistantMessage.content_ = answer;
        assistantMessage.meta_ = meta;
        chat.messages_.push_back(userMessage);
        chat.messages_.push_back(assistantMessage);
        SaveChat(chatsDirectory, chat);
        response.chat_id_ = chatId;
    } catch (const std::exception& error) {
        std::cerr << "Unable to save AI chat: " << error.what() << std::endl;
    }
    response.answer_ = answer;
    response.meta_ = meta;
    return response;
}

std::string HandleAiChats(const PiPedalConfiguration& config) {
    const fs::path directory = config.GetAiChatsDirectory();
    std::vector<AiChatSummary> summaries;
    if (fs::exists(directory)) {
        for (const auto& entry : fs::directory_iterator(directory)) {
            if (!entry.is_regular_file() || entry.path().extension() != ".json") continue;
            try {
                std::ifstream stream(entry.path());
                json_reader reader(stream);
                AiChat chat;
                reader.read(&chat);
                AiChatSummary summary;
                summary.id_ = chat.id_;
                summary.title_ = chat.title_.empty() ? "(sin titulo)" : chat.title_;
                summary.updated_ = chat.updated_;
                summary.n_ = static_cast<int>(chat.messages_.size());
                if (!summary.id_.empty()) summaries.push_back(summary);
            } catch (const std::exception&) {
                // Ignore unreadable chat files.
            }
        }
    }
    std::sort(summaries.begin(), summaries.end(), [](const AiChatSummary& a, const AiChatSummary& b) {
        if (a.updated_ != b.updated_) return a.updated_ > b.updated_;
        return a.id_ > b.id_;
    });
    std::ostringstream stream;
    json_writer writer(stream);
    writer.write(summaries);
    return stream.str();
}

std::string HandleAiChatRead(const PiPedalConfiguration& config, const std::string& id) {
    std::string chatId = SanitizeChatId(id);
    auto chat = LoadChat(config.GetAiChatsDirectory(), chatId);
    if (!chat) return MakeErrorJson("not found");
    std::ostringstream stream;
    json_writer writer(stream);
    writer.write(*chat);
    return stream.str();
}

// ---------- YouTube ----------

std::string YtDlpCommand() {
    return FindSystemCommand("yt-dlp", "/usr/bin/yt-dlp");
}

std::vector<YtSearchResult> SearchYouTube(const std::string& query) {
    std::string text = Trim(query);
    if (text.size() > 120) text.resize(120);
    if (text.empty()) return {};
    ProcessResult result = RunProcess(
        {YtDlpCommand(), "--flat-playlist", "--no-warnings", "--dump-single-json", "ytsearch10:" + text},
        "", 90);
    if (result.timedOut) throw std::runtime_error("yt-dlp tardó demasiado.");
    if (result.exitCode != 0) {
        std::string detail = LastLine(result.error);
        if (detail.empty()) detail = LastLine(result.output);
        if (detail.empty()) detail = "yt-dlp falló";
        throw std::runtime_error(detail);
    }
    YtDlpSearch parsed;
    std::istringstream stream(result.output);
    json_reader reader(stream);
    reader.read(&parsed);
    std::vector<YtSearchResult> results;
    for (const auto& entry : parsed.entries_) {
        if (entry.id_.empty()) continue;
        YtSearchResult item;
        item.id_ = entry.id_;
        item.title_ = entry.title_.empty() ? "(sin título)" : entry.title_;
        item.canal_ = !entry.uploader_.empty() ? entry.uploader_ : entry.channel_;
        item.dur_ = entry.duration_ ? static_cast<int>(*entry.duration_) : 0;
        results.push_back(item);
    }
    return results;
}

struct TempDirectory {
    fs::path path;
    ~TempDirectory() {
        if (!path.empty()) {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    }
};

YtDownloadResponse DownloadYouTube(const std::string& videoId, const fs::path& destinationDirectory) {
    std::string id = Trim(videoId);
    if (id.size() != 11 ||
        !std::all_of(id.begin(), id.end(), [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '-'; })) {
        throw std::runtime_error("id de video inválido");
    }
    std::string pattern = "/tmp/pipedal-youtube-XXXXXX";
    std::vector<char> buffer(pattern.begin(), pattern.end());
    buffer.push_back('\0');
    char* created = mkdtemp(buffer.data());
    if (!created) throw std::runtime_error("No pude crear el directorio temporal.");
    TempDirectory tempDirectory{fs::path(created)};
    std::string outputTemplate = (tempDirectory.path / "%(title)s - %(uploader)s.%(ext)s").string();
    ProcessResult result = RunProcess(
        {YtDlpCommand(), "--no-warnings", "--no-progress", "-x", "--audio-format", "mp3", "--audio-quality", "192K",
         "--print", "after_move:filepath", "-o", outputTemplate, "https://www.youtube.com/watch?v=" + id},
        "", 900);
    if (result.timedOut) throw std::runtime_error("yt-dlp tardó demasiado.");
    if (result.exitCode != 0) {
        std::string detail = LastLine(result.error);
        if (detail.empty()) detail = LastLine(result.output);
        if (detail.empty()) detail = "yt-dlp falló";
        throw std::runtime_error(detail);
    }
    std::string originPath = LastLine(result.output);
    if (originPath.empty() || !fs::exists(originPath)) throw std::runtime_error("yt-dlp no devolvió el archivo");
    fs::create_directories(destinationDirectory);
    fs::path origin(originPath);
    fs::path destination = destinationDirectory / origin.filename();
    fs::copy_file(origin, destination, fs::copy_options::overwrite_existing);
    chmod(destination.c_str(), S_IRUSR | S_IWUSR | S_IRGRP | S_IWGRP | S_IROTH);
    YtDownloadResponse response;
    response.file_ = destination.string();
    response.name_ = destination.filename().string();
    Lv2Log::info("ExtraFeatures: downloaded '%s' (%s).", id.c_str(), response.name_.c_str());
    return response;
}

// ---------- USB WiFi (NetworkManager via nmcli) ----------

std::string NmcliCommand() {
    return FindSystemCommand("nmcli", "/usr/bin/nmcli");
}

ProcessResult RunNmcli(const std::vector<std::string>& args, int timeoutSeconds = 30) {
    std::vector<std::string> command;
    command.push_back(NmcliCommand());
    command.insert(command.end(), args.begin(), args.end());
    return RunProcess(command, "", timeoutSeconds);
}

std::string NmcliError(const ProcessResult& result) {
    std::string detail = Trim(result.error);
    if (detail.empty()) detail = LastLine(result.output);
    if (detail.empty()) detail = "nmcli falló";
    return detail;
}

std::vector<std::string> SplitTerseFields(const std::string& line) {
    std::vector<std::string> fields;
    std::string current;
    bool escaped = false;
    for (char c : line) {
        if (escaped) {
            current.push_back(c);
            escaped = false;
        } else if (c == '\\') {
            escaped = true;
        } else if (c == ':') {
            fields.push_back(current);
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    fields.push_back(current);
    return fields;
}

std::string UnescapeTerse(const std::string& value) {
    std::string result;
    bool escaped = false;
    for (char c : value) {
        if (escaped) {
            result.push_back(c);
            escaped = false;
        } else if (c == '\\') {
            escaped = true;
        } else {
            result.push_back(c);
        }
    }
    return result;
}

bool UsbWifiDevicePresent(const std::string& device) {
    ProcessResult result = RunNmcli({"-t", "-f", "DEVICE", "device", "status"});
    if (result.exitCode != 0) return false;
    for (const auto& line : SplitLines(result.output)) {
        if (Trim(line) == device) return true;
    }
    return false;
}

std::string UsbWifiCurrentSsid(const std::string& device) {
    ProcessResult result = RunNmcli({"-t", "-g", "GENERAL.CONNECTION", "device", "show", device});
    if (result.exitCode != 0) return "";
    std::string value = Trim(UnescapeTerse(Trim(result.output)));
    if (value == "--") return "";
    return value;
}

std::vector<std::string> UsbWifiSavedNetworks(const std::string& device) {
    ProcessResult result = RunNmcli({"-t", "-f", "NAME,TYPE", "connection", "show"});
    if (result.exitCode != 0) return {};
    std::set<std::string> saved;
    for (const auto& line : SplitLines(result.output)) {
        if (line.empty()) continue;
        auto fields = SplitTerseFields(line);
        if (fields.size() < 2 || fields[1] != "802-11-wireless") continue;
        const std::string& name = fields[0];
        ProcessResult ifnameResult = RunNmcli({"-t", "-g", "connection.interface-name", "connection", "show", name});
        if (ifnameResult.exitCode != 0) continue;
        if (Trim(UnescapeTerse(Trim(ifnameResult.output))) != device) continue;
        ProcessResult ssidResult = RunNmcli({"-t", "-g", "802-11-wireless.ssid", "connection", "show", name});
        if (ssidResult.exitCode != 0) continue;
        std::string ssid = Trim(UnescapeTerse(Trim(ssidResult.output)));
        if (!ssid.empty()) saved.insert(ssid);
    }
    return std::vector<std::string>(saved.begin(), saved.end());
}

std::vector<UsbWifiNetwork> UsbWifiVisibleNetworks(const std::string& device, const std::vector<std::string>& saved) {
    ProcessResult result = RunNmcli({"-t", "-f", "SSID,SIGNAL,SECURITY", "device", "wifi", "list", "ifname", device});
    if (result.exitCode != 0) throw std::runtime_error(NmcliError(result));
    std::set<std::string> savedSet(saved.begin(), saved.end());
    std::map<std::string, UsbWifiNetwork> networks;
    for (const auto& line : SplitLines(result.output)) {
        if (line.empty()) continue;
        auto fields = SplitTerseFields(line);
        if (fields.size() < 3) continue;
        std::string ssid = Trim(fields[0]);
        if (ssid.empty()) continue;
        int signal = 0;
        try {
            signal = std::stoi(Trim(fields[1]));
        } catch (const std::exception&) {
            signal = 0;
        }
        std::string security = Trim(fields[2]);
        if (security == "--") security.clear();
        auto it = networks.find(ssid);
        if (it == networks.end()) {
            UsbWifiNetwork network;
            network.ssid_ = ssid;
            network.signal_ = signal;
            network.security_ = security;
            network.saved_ = savedSet.count(ssid) != 0;
            networks.emplace(ssid, network);
        } else if (signal > it->second.signal_) {
            it->second.signal_ = signal;
            if (!security.empty()) it->second.security_ = security;
        }
    }
    std::vector<UsbWifiNetwork> resultNetworks;
    for (auto& item : networks) resultNetworks.push_back(item.second);
    std::sort(resultNetworks.begin(), resultNetworks.end(), [](const UsbWifiNetwork& a, const UsbWifiNetwork& b) {
        if (a.signal_ != b.signal_) return a.signal_ > b.signal_;
        return a.ssid_ < b.ssid_;
    });
    return resultNetworks;
}

UsbWifiNetworksResponse BuildUsbWifiState(const std::string& device) {
    UsbWifiNetworksResponse response;
    response.device_ = device;
    response.present_ = UsbWifiDevicePresent(device);
    if (!response.present_) return response;
    response.connected_ = UsbWifiCurrentSsid(device);
    response.saved_ = UsbWifiSavedNetworks(device);
    response.networks_ = UsbWifiVisibleNetworks(device, response.saved_);
    return response;
}

UsbWifiActionResult AddUsbWifiNetwork(const UsbWifiAddRequest& request, const std::string& device) {
    UsbWifiActionResult result;
    std::string ssid = Trim(request.ssid_);
    std::string password = request.password_;
    if (ssid.empty() || ssid.size() > 32) throw std::runtime_error("SSID invalido");
    if (!password.empty() && (password.size() < 8 || password.size() > 63)) {
        throw std::runtime_error("La contrasena debe tener entre 8 y 63 caracteres");
    }
    auto saved = UsbWifiSavedNetworks(device);
    ProcessResult commandResult;
    if (std::find(saved.begin(), saved.end(), ssid) != saved.end()) {
        commandResult = RunNmcli({"connection", "modify", ssid, "802-11-wireless.ssid", ssid});
    } else {
        commandResult = RunNmcli({"connection", "add", "type", "wifi", "con-name", ssid, "ifname", device, "ssid", ssid});
    }
    if (commandResult.exitCode != 0) throw std::runtime_error(NmcliError(commandResult));
    std::vector<std::string> modifyArgs = {
        "connection", "modify", ssid, "connection.autoconnect", "yes",
        "802-11-wireless.hidden", request.hidden_ ? "yes" : "no"};
    if (!password.empty()) {
        modifyArgs.push_back("wifi-sec.key-mgmt");
        modifyArgs.push_back("wpa-psk");
        modifyArgs.push_back("wifi-sec.psk");
        modifyArgs.push_back(password);
    }
    commandResult = RunNmcli(modifyArgs);
    if (commandResult.exitCode != 0) throw std::runtime_error(NmcliError(commandResult));
    commandResult = RunNmcli({"connection", "up", ssid}, 60);
    result.connected_ = commandResult.exitCode == 0;
    if (!result.connected_) result.error_ = NmcliError(commandResult);
    return result;
}

void RemoveUsbWifiNetwork(const std::string& ssid, const std::string& device) {
    auto saved = UsbWifiSavedNetworks(device);
    if (std::find(saved.begin(), saved.end(), ssid) == saved.end()) {
        throw std::runtime_error("Red no registrada en " + device);
    }
    ProcessResult result = RunNmcli({"connection", "delete", ssid});
    if (result.exitCode != 0) throw std::runtime_error(NmcliError(result));
}

// ---------- HTTP wiring ----------

std::string ReadRequestBody(HttpRequest& request) {
    std::ostringstream stream;
    stream << request.get_body_input_stream().rdbuf();
    return stream.str();
}

void WriteJson(HttpResponse& response, const std::string& body) {
    response.set(HttpField::content_type, "application/json; charset=utf-8");
    response.set(HttpField::cache_control, "no-cache");
    response.setContentLength(body.size());
    response.setBody(body);
}

template <typename T>
T ReadJsonRequest(HttpRequest& request) {
    std::string body = ReadRequestBody(request);
    if (body.empty()) body = "{}";
    std::istringstream stream(body);
    json_reader reader(stream);
    T value;
    reader.read(&value);
    return value;
}

class ExtraFeaturesRequestHandler : public RequestHandler {
    const PiPedalConfiguration& config;

    std::string HandleGet(const uri& requestUri) {
        int count = requestUri.segment_count();
        if (count == 4 && requestUri.segment(2) == "ai" && requestUri.segment(3) == "chats") {
            return HandleAiChats(config);
        }
        if (count == 5 && requestUri.segment(2) == "ai" && requestUri.segment(3) == "chats") {
            return HandleAiChatRead(config, requestUri.segment(4));
        }
        if ((count == 4 && requestUri.segment(2) == "youtube" && requestUri.segment(3) == "search") ||
            (count == 5 && requestUri.segment(2) == "youtube" && requestUri.segment(3) == "music" && requestUri.segment(4) == "search")) {
            std::string query = requestUri.optionalQuery("q").value_or("");
            YtSearchResponse response;
            response.results_ = SearchYouTube(query);
            std::ostringstream stream;
            json_writer writer(stream);
            writer.write(response);
            return stream.str();
        }
        if (count == 4 && requestUri.segment(2) == "youtube" && requestUri.segment(3) == "download") {
            std::string id = requestUri.optionalQuery("id").value_or("");
            YtDownloadResponse response = DownloadYouTube(id, config.GetYoutubeDownloadDirectory());
            std::ostringstream stream;
            json_writer writer(stream);
            writer.write(response);
            return stream.str();
        }
        if (count == 4 && requestUri.segment(2) == "usb-wifi" && requestUri.segment(3) == "networks") {
            UsbWifiNetworksResponse response = BuildUsbWifiState(config.GetUsbWifiDevice());
            std::ostringstream stream;
            json_writer writer(stream);
            writer.write(response);
            return stream.str();
        }
        throw std::runtime_error("Ruta desconocida");
    }

    std::string HandlePost(const uri& requestUri, HttpRequest& request) {
        int count = requestUri.segment_count();
        if (count == 4 && requestUri.segment(2) == "ai" && requestUri.segment(3) == "chat") {
            AiChatRequest body = ReadJsonRequest<AiChatRequest>(request);
            AiChatResponse response = HandleAiChat(body, config);
            std::ostringstream stream;
            json_writer writer(stream);
            writer.write(response);
            return stream.str();
        }
        if (count == 4 && requestUri.segment(2) == "usb-wifi" && requestUri.segment(3) == "add") {
            UsbWifiAddRequest body = ReadJsonRequest<UsbWifiAddRequest>(request);
            UsbWifiActionResult response = AddUsbWifiNetwork(body, config.GetUsbWifiDevice());
            std::ostringstream stream;
            json_writer writer(stream);
            writer.write(response);
            return stream.str();
        }
        if (count == 4 && requestUri.segment(2) == "usb-wifi" && requestUri.segment(3) == "remove") {
            UsbWifiRemoveRequest body = ReadJsonRequest<UsbWifiRemoveRequest>(request);
            RemoveUsbWifiNetwork(Trim(body.ssid_), config.GetUsbWifiDevice());
            UsbWifiActionResult response;
            std::ostringstream stream;
            json_writer writer(stream);
            writer.write(response);
            return stream.str();
        }
        throw std::runtime_error("Ruta desconocida");
    }

public:
    explicit ExtraFeaturesRequestHandler(const PiPedalConfiguration& config)
        : RequestHandler("/api/extra"), config(config) {
    }

    void head_response(const uri&, HttpRequest&, HttpResponse& response, std::error_code&) override {
        response.set(HttpField::content_type, "application/json; charset=utf-8");
        response.setContentLength(0);
    }

    void get_response(const uri& requestUri, HttpRequest&, HttpResponse& response, std::error_code&) override {
        auto start = std::chrono::steady_clock::now();
        try {
            WriteJson(response, HandleGet(requestUri));
            double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (elapsed >= 1.0) {
                Lv2Log::info("ExtraFeatures: GET %s completed in %.2fs.", requestUri.str().c_str(), elapsed);
            }
        } catch (const std::exception& error) {
            Lv2Log::error("ExtraFeatures: GET %s failed: %s", requestUri.str().c_str(), error.what());
            WriteJson(response, MakeErrorJson(error.what()));
        }
    }

    void post_response(const uri& requestUri, HttpRequest& request, HttpResponse& response, std::error_code&) override {
        auto start = std::chrono::steady_clock::now();
        try {
            WriteJson(response, HandlePost(requestUri, request));
            double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (elapsed >= 1.0) {
                Lv2Log::info("ExtraFeatures: POST %s completed in %.2fs.", requestUri.str().c_str(), elapsed);
            }
        } catch (const std::exception& error) {
            Lv2Log::error("ExtraFeatures: POST %s failed: %s", requestUri.str().c_str(), error.what());
            WriteJson(response, MakeErrorJson(error.what()));
        }
    }
};

} // namespace

void pipedal::ConfigureExtraFeatures(WebServer& server, const PiPedalConfiguration& config) {
    server.AddRequestHandler(std::make_shared<ExtraFeaturesRequestHandler>(config));
}
