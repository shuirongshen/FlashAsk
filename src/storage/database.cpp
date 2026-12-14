#include "storage/database.h"
#include "platform/utf8.h"

#include <nlohmann/json.hpp>
#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <utility>

namespace flashask::storage {

using json = nlohmann::json;

namespace {

int64_t NowUnixSeconds() {
    using namespace std::chrono;
    return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}

struct StmtGuard {
    sqlite3_stmt* stmt = nullptr;
    ~StmtGuard() {
        if (stmt) sqlite3_finalize(stmt);
    }
    StmtGuard() = default;
    StmtGuard(const StmtGuard&) = delete;
    StmtGuard& operator=(const StmtGuard&) = delete;
};

std::string SerializeCitations(const std::vector<Citation>& citations) {
    if (citations.empty()) return {};
    json arr = json::array();
    for (const auto& c : citations) {
        arr.push_back({
            {"url", c.url},
            {"title", c.title},
            {"start_index", c.start_index},
            {"end_index", c.end_index}
        });
    }
    return arr.dump();
}

std::vector<Citation> DeserializeCitations(const std::string& raw) {
    std::vector<Citation> out;
    if (raw.empty()) return out;
    auto j = json::parse(raw, nullptr, false);
    if (j.is_discarded() || !j.is_array()) return out;
    for (const auto& item : j) {
        if (!item.is_object()) continue;
        Citation c;
        c.url = item.value("url", "");
        c.title = item.value("title", "");
        c.start_index = item.value("start_index", -1);
        c.end_index = item.value("end_index", -1);
        if (!c.url.empty() && utf8::IsSafeHttpUrl(c.url)) {
            out.push_back(std::move(c));
        }
    }
    return out;
}

std::string SerializeImages(const std::vector<ImageAttachment>& images) {
    if (images.empty()) return {};
    json arr = json::array();
    for (const auto& img : images) {
        arr.push_back({
            {"mime_type", img.mime_type},
            {"base64_data", img.base64_data},
            {"width", img.width},
            {"height", img.height},
            {"raw_bytes", img.raw_bytes}
        });
    }
    return arr.dump();
}

std::vector<ImageAttachment> DeserializeImages(const std::string& raw) {
    std::vector<ImageAttachment> out;
    if (raw.empty()) return out;
    auto j = json::parse(raw, nullptr, false);
    if (j.is_discarded() || !j.is_array()) return out;
    for (const auto& item : j) {
        if (!item.is_object()) continue;
        ImageAttachment img;
        img.mime_type = item.value("mime_type", "image/png");
        img.base64_data = item.value("base64_data", "");
        img.width = item.value("width", 0);
        img.height = item.value("height", 0);
        img.raw_bytes = item.value("raw_bytes", size_t{0});
        if (!img.base64_data.empty()) {
            out.push_back(std::move(img));
        }
    }
    return out;
}

std::string ColumnText(sqlite3_stmt* stmt, int col) {
    const unsigned char* p = sqlite3_column_text(stmt, col);
    int n = sqlite3_column_bytes(stmt, col);
    if (!p || n <= 0) return {};
    return std::string(reinterpret_cast<const char*>(p), static_cast<size_t>(n));
}

}  // namespace

Database::~Database() {
    Close();
}

void Database::Close() {
    image_reader_.reset();
    if (db_) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }
}

bool Database::ExecSimple(const char* sql, std::string* out_error) {
    char* errmsg = nullptr;
    int rc = sqlite3_exec(db_, sql, nullptr, nullptr, &errmsg);
    if (rc != SQLITE_OK) {
        if (out_error) {
            *out_error = errmsg ? errmsg : sqlite3_errmsg(db_);
        }
        if (errmsg) sqlite3_free(errmsg);
        return false;
    }
    return true;
}

bool Database::InitPragmas() {
    // Low-memory WAL configuration: 1MB page cache cap, foreign keys enabled, busy timeout.
    return ExecSimple(
        "PRAGMA journal_mode=WAL;"
        "PRAGMA synchronous=NORMAL;"
        "PRAGMA foreign_keys=ON;"
        "PRAGMA cache_size=-1024;"
        "PRAGMA temp_store=MEMORY;"
        "PRAGMA busy_timeout=3000;");
}

bool Database::CheckIntegrity() {
    StmtGuard sg;
    if (sqlite3_prepare_v2(db_, "PRAGMA quick_check;", -1, &sg.stmt, nullptr) != SQLITE_OK) {
        return false;
    }
    if (sqlite3_step(sg.stmt) != SQLITE_ROW) return false;
    return ColumnText(sg.stmt, 0) == "ok";
}

int Database::GetSchemaVersion() const {
    if (!db_) return 0;
    StmtGuard sg;
    if (sqlite3_prepare_v2(db_, "PRAGMA user_version;", -1, &sg.stmt, nullptr) != SQLITE_OK) {
        return 0;
    }
    if (sqlite3_step(sg.stmt) == SQLITE_ROW) {
        return sqlite3_column_int(sg.stmt, 0);
    }
    return 0;
}

bool Database::RunMigrations(std::string* out_error) {
    int ver = GetSchemaVersion();
    if (ver < 1) {
        const char* v1_sql = R"SQL(
BEGIN IMMEDIATE;
CREATE TABLE IF NOT EXISTS conversations (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    title TEXT NOT NULL,
    created_at INTEGER NOT NULL,
    updated_at INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_conversations_updated ON conversations(updated_at DESC);

CREATE TABLE IF NOT EXISTS messages (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    conversation_id INTEGER NOT NULL REFERENCES conversations(id) ON DELETE CASCADE,
    role INTEGER NOT NULL,
    content TEXT NOT NULL DEFAULT '',
    reasoning_content TEXT NOT NULL DEFAULT '',
    server_tool_calls_json TEXT NOT NULL DEFAULT '',
    citations_json TEXT NOT NULL DEFAULT '',
    images_json TEXT NOT NULL DEFAULT '',
    prompt_tokens INTEGER NOT NULL DEFAULT 0,
    completion_tokens INTEGER NOT NULL DEFAULT 0,
    total_tokens INTEGER NOT NULL DEFAULT 0,
    reasoning_tokens INTEGER NOT NULL DEFAULT 0,
    cache_hit_tokens INTEGER NOT NULL DEFAULT 0,
    cache_miss_tokens INTEGER NOT NULL DEFAULT 0,
    tool_search_count INTEGER NOT NULL DEFAULT 0,
    tool_fetch_count INTEGER NOT NULL DEFAULT 0,
    status INTEGER NOT NULL DEFAULT 0,
    error_message TEXT NOT NULL DEFAULT '',
    created_at INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_messages_conv ON messages(conversation_id, id ASC);

CREATE TABLE IF NOT EXISTS settings (
    key TEXT PRIMARY KEY,
    value TEXT NOT NULL
);

PRAGMA user_version = 1;
COMMIT;
)SQL";
        if (!ExecSimple(v1_sql, out_error)) {
            ExecSimple("ROLLBACK;");
            return false;
        }
    }
    return true;
}

bool Database::Open(const std::string& utf8_path, std::string* out_error) {
    Close();
    path_ = utf8_path;

    bool corrupt = false;
    auto open_and_init = [&]() -> bool {
        int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX;
        if (sqlite3_open_v2(utf8_path.c_str(), &db_, flags, nullptr) != SQLITE_OK) {
            if (out_error) *out_error = db_ ? sqlite3_errmsg(db_) : "sqlite3_open_v2 failed";
            Close();
            return false;
        }
        if (!CheckIntegrity()) {
            int rc = sqlite3_errcode(db_);
            corrupt = rc == SQLITE_CORRUPT || rc == SQLITE_NOTADB || rc == SQLITE_ROW;
            if (out_error) *out_error = "SQLite integrity check failed";
            Close();
            return false;
        }
        if (!InitPragmas()) {
            if (out_error) *out_error = "Failed to initialize SQLite pragmas";
            Close();
            return false;
        }
        if (!RunMigrations(out_error)) {
            Close();
            return false;
        }
        return true;
    };

    if (open_and_init()) {
        return true;
    }

    // If not in-memory and existing file is corrupted, quarantine corrupt file and recreate cleanly.
    if (corrupt && utf8_path != ":memory:") {
        std::error_code ec;
        auto from_utf8 = [](const std::string& value) {
            return std::filesystem::path(std::u8string(value.begin(), value.end()));
        };
        auto path = from_utf8(utf8_path);
        auto backup = from_utf8(utf8_path + ".corrupt." + std::to_string(NowUnixSeconds()));
        // A live WAL can contain the only copy of committed messages. Leave it for recovery.
        for (auto suffix : {"-wal", "-shm", "-journal"}) {
            if (std::filesystem::exists(from_utf8(utf8_path + suffix), ec) || ec) return false;
        }
        if (std::filesystem::exists(backup, ec) || ec) return false;
        std::filesystem::rename(path, backup, ec);
        if (ec) return false;
        if (out_error) out_error->clear();
        return open_and_init();
    }
    return false;
}

int64_t Database::CreateConversation(const std::string& title) {
    if (!db_) return 0;
    int64_t now = NowUnixSeconds();
    StmtGuard sg;
    const char* sql = "INSERT INTO conversations(title, created_at, updated_at) VALUES(?, ?, ?);";
    if (sqlite3_prepare_v2(db_, sql, -1, &sg.stmt, nullptr) != SQLITE_OK) return 0;
    std::string clean_title = utf8::Sanitize(title.empty() ? "新对话" : title);
    sqlite3_bind_text(sg.stmt, 1, clean_title.c_str(), static_cast<int>(clean_title.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(sg.stmt, 2, now);
    sqlite3_bind_int64(sg.stmt, 3, now);
    if (sqlite3_step(sg.stmt) != SQLITE_DONE) return 0;
    return sqlite3_last_insert_rowid(db_);
}

bool Database::RenameConversation(int64_t conversation_id, const std::string& new_title) {
    if (!db_) return false;
    StmtGuard sg;
    const char* sql = "UPDATE conversations SET title = ?, updated_at = ? WHERE id = ?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &sg.stmt, nullptr) != SQLITE_OK) return false;
    std::string clean = utf8::Sanitize(new_title);
    sqlite3_bind_text(sg.stmt, 1, clean.c_str(), static_cast<int>(clean.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(sg.stmt, 2, NowUnixSeconds());
    sqlite3_bind_int64(sg.stmt, 3, conversation_id);
    return sqlite3_step(sg.stmt) == SQLITE_DONE;
}

bool Database::DeleteConversation(int64_t conversation_id) {
    if (!db_) return false;
    StmtGuard sg;
    const char* sql = "DELETE FROM conversations WHERE id = ?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &sg.stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(sg.stmt, 1, conversation_id);
    return sqlite3_step(sg.stmt) == SQLITE_DONE;
}

bool Database::ClearAllHistory() {
    if (!db_) return false;
    bool ok = ExecSimple("DELETE FROM messages; DELETE FROM conversations;");
    if (ok) {
        ExecSimple("VACUUM;");
    }
    return ok;
}

std::vector<ConversationSummary> Database::ListConversations(int limit, int offset) const {
    std::vector<ConversationSummary> out;
    if (!db_) return out;
    StmtGuard sg;
    const char* sql =
        "SELECT c.id, c.title, c.created_at, c.updated_at, "
        "       (SELECT COUNT(*) FROM messages m WHERE m.conversation_id = c.id) "
        "FROM conversations c "
        "ORDER BY c.updated_at DESC, c.id DESC "
        "LIMIT ? OFFSET ?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &sg.stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int(sg.stmt, 1, limit);
    sqlite3_bind_int(sg.stmt, 2, offset);
    while (sqlite3_step(sg.stmt) == SQLITE_ROW) {
        ConversationSummary cs;
        cs.id = sqlite3_column_int64(sg.stmt, 0);
        cs.title = ColumnText(sg.stmt, 1);
        cs.created_at = sqlite3_column_int64(sg.stmt, 2);
        cs.updated_at = sqlite3_column_int64(sg.stmt, 3);
        cs.message_count = sqlite3_column_int(sg.stmt, 4);
        out.push_back(std::move(cs));
    }
    return out;
}

std::vector<ConversationSummary> Database::SearchConversations(const std::string& query, int limit) const {
    if (query.empty()) return ListConversations(limit, 0);
    std::vector<ConversationSummary> out;
    if (!db_) return out;

    // Escape LIKE wildcards
    std::string pattern = "%";
    for (char c : query) {
        if (c == '%' || c == '_' || c == '\\') pattern.push_back('\\');
        pattern.push_back(c);
    }
    pattern.push_back('%');

    StmtGuard sg;
    const char* sql =
        "SELECT DISTINCT c.id, c.title, c.created_at, c.updated_at, "
        "       (SELECT COUNT(*) FROM messages m2 WHERE m2.conversation_id = c.id) "
        "FROM conversations c "
        "LEFT JOIN messages m ON m.conversation_id = c.id "
        "WHERE c.title LIKE ? ESCAPE '\\' OR m.content LIKE ? ESCAPE '\\' "
        "ORDER BY c.updated_at DESC, c.id DESC "
        "LIMIT ?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &sg.stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_text(sg.stmt, 1, pattern.c_str(), static_cast<int>(pattern.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(sg.stmt, 2, pattern.c_str(), static_cast<int>(pattern.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int(sg.stmt, 3, limit);
    while (sqlite3_step(sg.stmt) == SQLITE_ROW) {
        ConversationSummary cs;
        cs.id = sqlite3_column_int64(sg.stmt, 0);
        cs.title = ColumnText(sg.stmt, 1);
        cs.created_at = sqlite3_column_int64(sg.stmt, 2);
        cs.updated_at = sqlite3_column_int64(sg.stmt, 3);
        cs.message_count = sqlite3_column_int(sg.stmt, 4);
        out.push_back(std::move(cs));
    }
    return out;
}

int64_t Database::InsertMessage(const Message& msg) {
    if (!db_ || msg.load_images) return 0;
    int64_t now = msg.created_at > 0 ? msg.created_at : NowUnixSeconds();
    std::string citations_json = SerializeCitations(msg.citations);
    std::string images_json = SerializeImages(msg.images);
    std::string content = utf8::Sanitize(msg.content);
    std::string reasoning = utf8::Sanitize(msg.reasoning_content);

    StmtGuard sg;
    const char* sql =
        "INSERT INTO messages("
        "conversation_id, role, content, reasoning_content, server_tool_calls_json, "
        "citations_json, images_json, prompt_tokens, completion_tokens, total_tokens, "
        "reasoning_tokens, cache_hit_tokens, cache_miss_tokens, tool_search_count, "
        "tool_fetch_count, status, error_message, created_at"
        ") VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?);";
    if (sqlite3_prepare_v2(db_, sql, -1, &sg.stmt, nullptr) != SQLITE_OK) return 0;

    sqlite3_bind_int64(sg.stmt, 1, msg.conversation_id);
    sqlite3_bind_int(sg.stmt, 2, static_cast<int>(msg.role));
    sqlite3_bind_text(sg.stmt, 3, content.c_str(), static_cast<int>(content.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(sg.stmt, 4, reasoning.c_str(), static_cast<int>(reasoning.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(sg.stmt, 5, msg.server_tool_calls_json.c_str(),
                      static_cast<int>(msg.server_tool_calls_json.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(sg.stmt, 6, citations_json.c_str(), static_cast<int>(citations_json.size()), SQLITE_TRANSIENT);
    // images_json outlives sg and is never modified while the statement exists.
    if (sqlite3_bind_text(sg.stmt, 7, images_json.c_str(), static_cast<int>(images_json.size()), SQLITE_STATIC) != SQLITE_OK)
        return 0;
    sqlite3_bind_int64(sg.stmt, 8, msg.usage.prompt_tokens);
    sqlite3_bind_int64(sg.stmt, 9, msg.usage.completion_tokens);
    sqlite3_bind_int64(sg.stmt, 10, msg.usage.total_tokens);
    sqlite3_bind_int64(sg.stmt, 11, msg.usage.reasoning_tokens);
    sqlite3_bind_int64(sg.stmt, 12, msg.usage.cache_hit_tokens);
    sqlite3_bind_int64(sg.stmt, 13, msg.usage.cache_miss_tokens);
    sqlite3_bind_int64(sg.stmt, 14, msg.usage.tool_search_count);
    sqlite3_bind_int64(sg.stmt, 15, msg.usage.tool_fetch_count);
    sqlite3_bind_int(sg.stmt, 16, static_cast<int>(msg.status));
    sqlite3_bind_text(sg.stmt, 17, msg.error_message.c_str(), static_cast<int>(msg.error_message.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(sg.stmt, 18, now);

    if (sqlite3_step(sg.stmt) != SQLITE_DONE) return 0;
    int64_t row_id = sqlite3_last_insert_rowid(db_);

    // Touch parent conversation updated_at
    StmtGuard upd;
    if (sqlite3_prepare_v2(db_, "UPDATE conversations SET updated_at = ? WHERE id = ?;", -1, &upd.stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(upd.stmt, 1, now);
        sqlite3_bind_int64(upd.stmt, 2, msg.conversation_id);
        sqlite3_step(upd.stmt);
    }
    return row_id;
}

bool Database::UpdateMessage(const Message& msg) {
    if (!db_ || msg.id <= 0) return false;
    std::string citations_json = SerializeCitations(msg.citations);
    std::string content = utf8::Sanitize(msg.content);
    std::string reasoning = utf8::Sanitize(msg.reasoning_content);

    StmtGuard sg;
    const char* sql =
        "UPDATE messages SET "
        "content=?, reasoning_content=?, server_tool_calls_json=?, citations_json=?, "
        "prompt_tokens=?, completion_tokens=?, total_tokens=?, reasoning_tokens=?, "
        "cache_hit_tokens=?, cache_miss_tokens=?, tool_search_count=?, tool_fetch_count=?, "
        "status=?, error_message=? "
        "WHERE id=?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &sg.stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(sg.stmt, 1, content.c_str(), static_cast<int>(content.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(sg.stmt, 2, reasoning.c_str(), static_cast<int>(reasoning.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(sg.stmt, 3, msg.server_tool_calls_json.c_str(),
                      static_cast<int>(msg.server_tool_calls_json.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(sg.stmt, 4, citations_json.c_str(), static_cast<int>(citations_json.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(sg.stmt, 5, msg.usage.prompt_tokens);
    sqlite3_bind_int64(sg.stmt, 6, msg.usage.completion_tokens);
    sqlite3_bind_int64(sg.stmt, 7, msg.usage.total_tokens);
    sqlite3_bind_int64(sg.stmt, 8, msg.usage.reasoning_tokens);
    sqlite3_bind_int64(sg.stmt, 9, msg.usage.cache_hit_tokens);
    sqlite3_bind_int64(sg.stmt, 10, msg.usage.cache_miss_tokens);
    sqlite3_bind_int64(sg.stmt, 11, msg.usage.tool_search_count);
    sqlite3_bind_int64(sg.stmt, 12, msg.usage.tool_fetch_count);
    sqlite3_bind_int(sg.stmt, 13, static_cast<int>(msg.status));
    sqlite3_bind_text(sg.stmt, 14, msg.error_message.c_str(), static_cast<int>(msg.error_message.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(sg.stmt, 15, msg.id);

    if (sqlite3_step(sg.stmt) != SQLITE_DONE) return false;

    StmtGuard upd;
    if (sqlite3_prepare_v2(db_, "UPDATE conversations SET updated_at = ? WHERE id = ?;", -1, &upd.stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(upd.stmt, 1, NowUnixSeconds());
        sqlite3_bind_int64(upd.stmt, 2, msg.conversation_id);
        sqlite3_step(upd.stmt);
    }
    return true;
}

bool Database::DeleteMessage(int64_t message_id) {
    if (!db_) return false;
    StmtGuard sg;
    if (sqlite3_prepare_v2(db_, "DELETE FROM messages WHERE id = ?;", -1, &sg.stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(sg.stmt, 1, message_id);
    return sqlite3_step(sg.stmt) == SQLITE_DONE;
}

void Database::DeferImages(Message& m) const {
    if (!db_ || m.id <= 0 || m.images.empty() || m.load_images || path_ == ":memory:") return;
    auto reader = image_reader_.lock();
    if (!reader) {
        sqlite3* raw = nullptr;
        const int flags = SQLITE_OPEN_READONLY | SQLITE_OPEN_FULLMUTEX;
        if (sqlite3_open_v2(path_.c_str(), &raw, flags, nullptr) != SQLITE_OK) {
            sqlite3_close_v2(raw);
            return; // Keep the resident data if a separate reader is unavailable.
        }
        reader.reset(raw, sqlite3_close_v2);
        sqlite3_exec(raw, "PRAGMA cache_size=-256;", nullptr, nullptr, nullptr);
        image_reader_ = reader;
    }
    m.load_images = [reader, id=m.id, conv=m.conversation_id]() -> std::vector<ImageAttachment> {
        std::string raw;
        {
            StmtGuard sg;
            const char* sql = "SELECT images_json FROM messages WHERE id=? AND conversation_id=?";
            if (sqlite3_prepare_v2(reader.get(), sql, -1, &sg.stmt, nullptr) != SQLITE_OK) return {};
            sqlite3_bind_int64(sg.stmt, 1, id);
            sqlite3_bind_int64(sg.stmt, 2, conv);
            if (sqlite3_step(sg.stmt) != SQLITE_ROW) return {};
            raw = ColumnText(sg.stmt, 0);
        }
        return DeserializeImages(raw);
    };
    for (auto& img : m.images) std::string{}.swap(img.base64_data);
}

std::vector<Message> Database::GetMessages(int64_t conversation_id, int limit, int offset, bool defer_images) const {
    std::vector<Message> out;
    if (!db_) return out;
    StmtGuard sg;
    const char* sql =
        "SELECT id, conversation_id, role, content, reasoning_content, server_tool_calls_json, "
        "       citations_json, images_json, prompt_tokens, completion_tokens, total_tokens, "
        "       reasoning_tokens, cache_hit_tokens, cache_miss_tokens, tool_search_count, "
        "       tool_fetch_count, status, error_message, created_at "
        "FROM messages "
        "WHERE conversation_id = ? "
        "ORDER BY id ASC "
        "LIMIT ? OFFSET ?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &sg.stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int64(sg.stmt, 1, conversation_id);
    sqlite3_bind_int(sg.stmt, 2, limit);
    sqlite3_bind_int(sg.stmt, 3, offset);

    while (sqlite3_step(sg.stmt) == SQLITE_ROW) {
        Message m;
        m.id = sqlite3_column_int64(sg.stmt, 0);
        m.conversation_id = sqlite3_column_int64(sg.stmt, 1);
        m.role = static_cast<MessageRole>(sqlite3_column_int(sg.stmt, 2));
        m.content = ColumnText(sg.stmt, 3);
        m.reasoning_content = ColumnText(sg.stmt, 4);
        m.server_tool_calls_json = ColumnText(sg.stmt, 5);
        m.citations = DeserializeCitations(ColumnText(sg.stmt, 6));
        m.images = DeserializeImages(ColumnText(sg.stmt, 7));
        if (defer_images) DeferImages(m);
        m.usage.prompt_tokens = sqlite3_column_int64(sg.stmt, 8);
        m.usage.completion_tokens = sqlite3_column_int64(sg.stmt, 9);
        m.usage.total_tokens = sqlite3_column_int64(sg.stmt, 10);
        m.usage.reasoning_tokens = sqlite3_column_int64(sg.stmt, 11);
        m.usage.cache_hit_tokens = sqlite3_column_int64(sg.stmt, 12);
        m.usage.cache_miss_tokens = sqlite3_column_int64(sg.stmt, 13);
        m.usage.tool_search_count = sqlite3_column_int64(sg.stmt, 14);
        m.usage.tool_fetch_count = sqlite3_column_int64(sg.stmt, 15);
        m.status = static_cast<MessageStatus>(sqlite3_column_int(sg.stmt, 16));
        m.error_message = ColumnText(sg.stmt, 17);
        m.created_at = sqlite3_column_int64(sg.stmt, 18);
        out.push_back(std::move(m));
    }
    return out;
}

std::vector<Message> Database::GetRecentMessages(int64_t conversation_id, int limit, bool defer_images) const {
    if (!db_ || limit <= 0) return {};
    StmtGuard sg;
    if (sqlite3_prepare_v2(db_, "SELECT COUNT(*) FROM messages WHERE conversation_id=?;",
                           -1, &sg.stmt, nullptr) != SQLITE_OK) return {};
    sqlite3_bind_int64(sg.stmt, 1, conversation_id);
    if (sqlite3_step(sg.stmt) != SQLITE_ROW) return {};
    int offset = std::max(0, sqlite3_column_int(sg.stmt, 0) - limit);
    return GetMessages(conversation_id, limit, offset, defer_images);
}

int Database::RecoverInterruptedStreams() {
    if (!db_) return 0;
    StmtGuard sg;
    const char* sql = "UPDATE messages SET status = ?, error_message = '上次生成未完成' WHERE status = ?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &sg.stmt, nullptr) != SQLITE_OK) return 0;
    sqlite3_bind_int(sg.stmt, 1, static_cast<int>(MessageStatus::Aborted));
    sqlite3_bind_int(sg.stmt, 2, static_cast<int>(MessageStatus::Streaming));
    if (sqlite3_step(sg.stmt) != SQLITE_DONE) return 0;
    return sqlite3_changes(db_);
}

AppSettings Database::LoadSettings() const {
    AppSettings s;
    if (!db_) return s;
    StmtGuard sg;
    if (sqlite3_prepare_v2(db_, "SELECT key, value FROM settings;", -1, &sg.stmt, nullptr) != SQLITE_OK) {
        return s;
    }
    while (sqlite3_step(sg.stmt) == SQLITE_ROW) {
        std::string k = ColumnText(sg.stmt, 0);
        std::string v = ColumnText(sg.stmt, 1);
        try {
            if (k == "hotkey_modifiers") s.hotkey_modifiers = static_cast<uint32_t>(std::stoul(v));
            else if (k == "hotkey_vk") s.hotkey_vk = static_cast<uint32_t>(std::stoul(v));
            else if (k == "dark_theme") s.dark_theme = (v == "1");
            else if (k == "follow_system_theme") s.follow_system_theme = (v == "1");
            else if (k == "autostart") s.autostart = (v == "1");
            else if (k == "thinking_enabled") s.thinking_enabled = (v == "1");
            else if (k == "web_search_enabled") s.web_search_enabled = (v == "1");
            else if (k == "low_detail_history_images") s.low_detail_history_images = (v == "1");
            else if (k == "auto_capture_enabled") s.auto_capture_enabled = (v == "1");
            else if (k == "capture_notice_shown") s.capture_notice_shown = (v == "1");
            else if (k == "window_width") s.window_width = std::clamp(std::stoi(v), 480, 1600);
            else if (k == "window_height") s.window_height = std::clamp(std::stoi(v), 360, 1200);
        } catch (...) {
            // Ignore corrupted setting value and retain default
        }
    }
    return s;
}

bool Database::SaveSettings(const AppSettings& s) {
    if (!db_) return false;
    if (!ExecSimple("BEGIN IMMEDIATE;")) return false;
    auto put = [&](const char* key, const std::string& val) -> bool {
        StmtGuard sg;
        if (sqlite3_prepare_v2(db_, "INSERT OR REPLACE INTO settings(key, value) VALUES(?, ?);", -1, &sg.stmt, nullptr) != SQLITE_OK) {
            return false;
        }
        sqlite3_bind_text(sg.stmt, 1, key, -1, SQLITE_STATIC);
        sqlite3_bind_text(sg.stmt, 2, val.c_str(), static_cast<int>(val.size()), SQLITE_TRANSIENT);
        return sqlite3_step(sg.stmt) == SQLITE_DONE;
    };

    bool ok = put("hotkey_modifiers", std::to_string(s.hotkey_modifiers)) &&
              put("hotkey_vk", std::to_string(s.hotkey_vk)) &&
              put("dark_theme", s.dark_theme ? "1" : "0") &&
              put("follow_system_theme", s.follow_system_theme ? "1" : "0") &&
              put("autostart", s.autostart ? "1" : "0") &&
              put("thinking_enabled", s.thinking_enabled ? "1" : "0") &&
              put("web_search_enabled", s.web_search_enabled ? "1" : "0") &&
              put("low_detail_history_images", s.low_detail_history_images ? "1" : "0") &&
              put("auto_capture_enabled", s.auto_capture_enabled ? "1" : "0") &&
              put("capture_notice_shown", s.capture_notice_shown ? "1" : "0") &&
              put("window_width", std::to_string(s.window_width)) &&
              put("window_height", std::to_string(s.window_height));
    if (ok) {
        return ExecSimple("COMMIT;");
    }
    ExecSimple("ROLLBACK;");
    return false;
}

void Database::ShrinkMemory() {
    if (db_) {
        sqlite3_db_release_memory(db_);
    }
}

}  // namespace flashask::storage
