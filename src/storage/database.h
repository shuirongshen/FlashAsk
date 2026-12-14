#pragma once

#include "storage/models.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct sqlite3;

namespace flashask::storage {

// Lightweight SQLite3 local storage with WAL mode, schema migrations,
// paginated queries, search, and corruption recovery.
class Database {
public:
    Database() = default;
    ~Database();

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    // Opens (or creates) the SQLite database at `utf8_path`, runs integrity check & migrations.
    // If the file is corrupt, backs it up as `<path>.corrupt.<ts>` and recreates a clean DB.
    bool Open(const std::string& utf8_path, std::string* out_error = nullptr);
    void Close();
    bool IsOpen() const noexcept { return db_ != nullptr; }

    // Schema version for verification/testing.
    int GetSchemaVersion() const;

    // Conversations
    int64_t CreateConversation(const std::string& title);
    bool RenameConversation(int64_t conversation_id, const std::string& new_title);
    bool DeleteConversation(int64_t conversation_id);
    bool ClearAllHistory();

    // Paginated conversation listing (newest updated first).
    std::vector<ConversationSummary> ListConversations(int limit, int offset) const;

    // Simple keyword search across conversation titles and message contents.
    std::vector<ConversationSummary> SearchConversations(const std::string& query, int limit) const;

    // Messages
    int64_t InsertMessage(const Message& msg);
    bool UpdateMessage(const Message& msg);
    bool DeleteMessage(int64_t message_id);

    // Paginated messages for a conversation (chronological order).
    std::vector<Message> GetMessages(int64_t conversation_id, int limit = 200, int offset = 0,
                                     bool defer_images = false) const;

    std::vector<Message> GetRecentMessages(int64_t conversation_id, int limit, bool defer_images = false) const;
    void DeferImages(Message& stored) const;

    // Marks any messages left in Streaming status (e.g. after unexpected crash/exit) as Aborted.
    int RecoverInterruptedStreams();

    // Settings (non-sensitive UI/hotkey preferences only; NEVER stores API Key).
    AppSettings LoadSettings() const;
    bool SaveSettings(const AppSettings& settings);

    // Releases excess SQLite page cache memory (called when window hides).
    void ShrinkMemory();

private:
    bool InitPragmas();
    bool CheckIntegrity();
    bool RunMigrations(std::string* out_error);
    bool ExecSimple(const char* sql, std::string* out_error = nullptr);

    sqlite3* db_ = nullptr;
    mutable std::weak_ptr<sqlite3> image_reader_;
    std::string path_;
};

}  // namespace flashask::storage
