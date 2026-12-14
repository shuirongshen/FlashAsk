# Third-Party Licenses

FlashAsk keeps third-party dependencies strictly minimal. All bundled dependencies are compatible with the MIT License.

| Dependency | Version | License | Usage | Source |
| :--- | :--- | :--- | :--- | :--- |
| SQLite Amalgamation (`sqlite3.c`, `sqlite3.h`) | 3.53.4 | Public Domain | Local conversation & settings database | https://www.sqlite.org/ |
| nlohmann/json | 3.11.2 | MIT License | DeepSeek Chat Completions JSON serialization & parsing | https://github.com/nlohmann/json |

All Windows graphics, networking, imaging, and credential storage features use native Windows OS APIs (Win32, Direct2D, DirectWrite, WinHTTP, WIC, Windows Credential Manager) with no bundled third-party runtimes.
