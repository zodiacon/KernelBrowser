#include "pch.h"
#include "SymbolDb.h"
#include <sqlite3.h>
#include <cstdlib>

namespace {
	constexpr char const* SchemaVersion = "1";

	constexpr char const* Schema = R"(
CREATE TABLE IF NOT EXISTS meta(key TEXT PRIMARY KEY, value TEXT);
CREATE TABLE IF NOT EXISTS versions(id INTEGER PRIMARY KEY, name TEXT UNIQUE NOT NULL, indexed INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS blobs(id INTEGER PRIMARY KEY, key TEXT UNIQUE NOT NULL, indexed INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS files(version_id INTEGER NOT NULL, path TEXT NOT NULL, blob_id INTEGER NOT NULL,
	PRIMARY KEY(version_id, path)) WITHOUT ROWID;
CREATE INDEX IF NOT EXISTS files_blob ON files(blob_id, version_id);
CREATE TABLE IF NOT EXISTS names(id INTEGER PRIMARY KEY, name TEXT UNIQUE NOT NULL);
CREATE TABLE IF NOT EXISTS defs(name_id INTEGER NOT NULL, blob_id INTEGER NOT NULL, kind INTEGER NOT NULL,
	line INTEGER NOT NULL, col INTEGER NOT NULL, end_line INTEGER NOT NULL, scope_id INTEGER);
CREATE INDEX IF NOT EXISTS defs_name ON defs(name_id);
CREATE INDEX IF NOT EXISTS defs_blob ON defs(blob_id);
)";

	constexpr char const* DropAll = R"(
DROP TABLE IF EXISTS defs; DROP TABLE IF EXISTS names; DROP TABLE IF EXISTS files;
DROP TABLE IF EXISTS blobs; DROP TABLE IF EXISTS versions; DROP TABLE IF EXISTS meta;
)";

	// Resets a statement when it goes out of scope
	struct Use {
		sqlite3_stmt* s;
		explicit Use(sqlite3_stmt* stmt) : s(stmt) {}
		~Use() {
			sqlite3_reset(s);
			sqlite3_clear_bindings(s);
		}
		Use& Text(int i, std::string_view v) {
			sqlite3_bind_text(s, i, v.data(), static_cast<int>(v.size()), SQLITE_TRANSIENT);
			return *this;
		}
		Use& Int(int i, int64_t v) {
			sqlite3_bind_int64(s, i, v);
			return *this;
		}
		Use& Null(int i) {
			sqlite3_bind_null(s, i);
			return *this;
		}
		bool Step() { return sqlite3_step(s) == SQLITE_ROW; }
		int64_t ColInt(int i) const { return sqlite3_column_int64(s, i); }
		std::string ColText(int i) const {
			auto p = reinterpret_cast<char const*>(sqlite3_column_text(s, i));
			return p ? std::string(p, sqlite3_column_bytes(s, i)) : std::string();
		}
	};
}

SymbolDb::~SymbolDb() {
	Close();
}

bool SymbolDb::Open(std::filesystem::path const& path) {
	Close();
	std::error_code ec;
	std::filesystem::create_directories(path.parent_path(), ec);
	auto u8 = path.u8string();
	if (sqlite3_open_v2(reinterpret_cast<char const*>(u8.c_str()), &m_Db,
		SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX, nullptr) != SQLITE_OK) {
		Close();
		return false;
	}
	return Initialize();
}

bool SymbolDb::OpenInMemory() {
	Close();
	if (sqlite3_open(":memory:", &m_Db) != SQLITE_OK) {
		Close();
		return false;
	}
	return Initialize();
}

void SymbolDb::Close() {
	FinalizeStatements();
	m_NameCache.clear();
	if (m_Db) {
		sqlite3_close(m_Db);
		m_Db = nullptr;
	}
}

std::filesystem::path SymbolDb::DefaultPathFor(std::string const& location) {
	std::filesystem::path base;
	wchar_t* appData = nullptr;
	size_t len = 0;
	if (_wdupenv_s(&appData, &len, L"LOCALAPPDATA") == 0 && appData) {
		base = appData;
		free(appData);
	}
	else {
		base = std::filesystem::temp_directory_path();
	}

	std::string_view loc = location;
	while (!loc.empty() && (loc.back() == '/' || loc.back() == '\\'))
		loc.remove_suffix(1);
	if (loc.ends_with(".git"))
		loc.remove_suffix(4);
	while (!loc.empty() && (loc.back() == '/' || loc.back() == '\\'))
		loc.remove_suffix(1);
	auto slash = loc.find_last_of("/\\");
	auto name = slash == std::string_view::npos ? loc : loc.substr(slash + 1);
	if (name.empty())
		name = "kernel";

	auto file = std::format("{}-{:016x}.db", name, std::hash<std::string>{}(location));
	return base / L"KernelBrowser" / std::filesystem::path(std::u8string_view(reinterpret_cast<char8_t const*>(file.data()), file.size()));
}

bool SymbolDb::Exec(char const* sql) {
	return sqlite3_exec(m_Db, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
}

sqlite3_stmt* SymbolDb::Prepare(char const* sql) {
	// prepared once per connection, by their text
	if (auto it = m_Statements.find(sql); it != m_Statements.end())
		return it->second;
	sqlite3_stmt* stmt = nullptr;
	if (sqlite3_prepare_v3(m_Db, sql, -1, SQLITE_PREPARE_PERSISTENT, &stmt, nullptr) != SQLITE_OK)
		return nullptr;
	m_Statements.emplace(sql, stmt);
	return stmt;
}

void SymbolDb::FinalizeStatements() {
	for (auto& [sql, stmt] : m_Statements)
		sqlite3_finalize(stmt);
	m_Statements.clear();
}

bool SymbolDb::Initialize() {
	sqlite3_busy_timeout(m_Db, 10000);
	Exec("PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA temp_store=MEMORY; PRAGMA cache_size=-65536;");

	// a different schema is rebuilt: the index can always be made again from the sources
	bool current = false;
	if (Exec(Schema)) {
		auto check = Prepare("SELECT value FROM meta WHERE key='schema'");
		if (check) {
			Use q(check);
			current = q.Step() && q.ColText(0) == SchemaVersion;
		}
	}
	if (!current) {
		FinalizeStatements();
		if (!Exec(DropAll) || !Exec(Schema))
			return false;
		Exec(std::format("INSERT OR REPLACE INTO meta(key, value) VALUES('schema', '{}')", SchemaVersion).c_str());
	}

	m_InsertName = Prepare("INSERT OR IGNORE INTO names(name) VALUES(?1)");
	m_SelectName = Prepare("SELECT id FROM names WHERE name = ?1");
	m_InsertDef = Prepare("INSERT INTO defs(name_id, blob_id, kind, line, col, end_line, scope_id) VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7)");
	m_FindDefs = Prepare(R"(
SELECT f.path, d.kind, d.line, d.col, d.end_line, s.name
FROM names n
JOIN defs d ON d.name_id = n.id
JOIN files f ON f.blob_id = d.blob_id AND f.version_id = (SELECT id FROM versions WHERE name = ?2)
LEFT JOIN names s ON s.id = d.scope_id
WHERE n.name = ?1)");
	m_NameExists = Prepare("SELECT 1 FROM names n WHERE n.name = ?1 AND EXISTS(SELECT 1 FROM defs d WHERE d.name_id = n.id)");
	m_FileDefs = Prepare(R"(
SELECT n.name, d.kind, d.line, d.col, d.end_line, s.name
FROM files f
JOIN defs d ON d.blob_id = f.blob_id
JOIN names n ON n.id = d.name_id
LEFT JOIN names s ON s.id = d.scope_id
WHERE f.version_id = (SELECT id FROM versions WHERE name = ?1) AND f.path = ?2
ORDER BY d.line)");

	return m_InsertName && m_SelectName && m_InsertDef && m_FindDefs && m_NameExists && m_FileDefs;
}

void SymbolDb::BeginTransaction() {
	Exec("BEGIN");
}

void SymbolDb::Commit() {
	Exec("COMMIT");
}

int64_t SymbolDb::GetOrCreateVersion(std::string_view name) {
	{
		Use insert(Prepare("INSERT OR IGNORE INTO versions(name) VALUES(?1)"));
		insert.Text(1, name).Step();
	}
	Use select(Prepare("SELECT id FROM versions WHERE name = ?1"));
	return select.Text(1, name).Step() ? select.ColInt(0) : 0;
}

bool SymbolDb::IsVersionIndexed(std::string_view name) {
	Use q(Prepare("SELECT indexed FROM versions WHERE name = ?1"));
	return q.Text(1, name).Step() && q.ColInt(0) != 0;
}

void SymbolDb::SetVersionIndexed(int64_t versionId, bool indexed) {
	Use q(Prepare("UPDATE versions SET indexed = ?2 WHERE id = ?1"));
	q.Int(1, versionId).Int(2, indexed ? 1 : 0).Step();
}

std::vector<PendingBlob> SymbolDb::RegisterFiles(int64_t versionId, std::vector<SourceFile> const& files) {
	std::vector<PendingBlob> pending;
	{
		Use clear(Prepare("DELETE FROM files WHERE version_id = ?1"));
		clear.Int(1, versionId).Step();
	}
	auto insertBlob = Prepare("INSERT OR IGNORE INTO blobs(key) VALUES(?1)");
	auto selectBlob = Prepare("SELECT id, indexed FROM blobs WHERE key = ?1");
	auto insertFile = Prepare("INSERT OR REPLACE INTO files(version_id, path, blob_id) VALUES(?1, ?2, ?3)");

	std::unordered_set<int64_t> seen;
	for (auto const& file : files) {
		Use(insertBlob).Text(1, file.Key).Step();
		int64_t blobId = 0;
		bool indexed = false;
		{
			Use q(selectBlob);
			if (!q.Text(1, file.Key).Step())
				continue;
			blobId = q.ColInt(0);
			indexed = q.ColInt(1) != 0;
		}
		Use(insertFile).Int(1, versionId).Text(2, file.Path).Int(3, blobId).Step();
		if (!indexed && seen.insert(blobId).second)
			pending.push_back({ blobId, file });
	}
	return pending;
}

int64_t SymbolDb::InternName(std::string_view name) {
	auto key = std::string(name);
	if (auto it = m_NameCache.find(key); it != m_NameCache.end())
		return it->second;
	Use(m_InsertName).Text(1, name).Step();
	Use q(m_SelectName);
	auto id = q.Text(1, name).Step() ? q.ColInt(0) : 0;
	m_NameCache.emplace(std::move(key), id);
	return id;
}

void SymbolDb::StoreDefinitions(int64_t blobId, std::vector<SymbolDef> const& definitions) {
	{
		Use clear(Prepare("DELETE FROM defs WHERE blob_id = ?1"));
		clear.Int(1, blobId).Step();
	}
	for (auto const& def : definitions) {
		Use q(m_InsertDef);
		q.Int(1, InternName(def.Name)).Int(2, blobId).Int(3, static_cast<int>(def.Kind))
			.Int(4, def.Line).Int(5, def.Column).Int(6, def.EndLine);
		if (def.Scope.empty())
			q.Null(7);
		else
			q.Int(7, InternName(def.Scope));
		q.Step();
	}
	Use mark(Prepare("UPDATE blobs SET indexed = 1 WHERE id = ?1"));
	mark.Int(1, blobId).Step();
}

std::vector<DefinitionLocation> SymbolDb::FindDefinitions(std::string_view version, std::string_view name) {
	std::vector<DefinitionLocation> result;
	Use q(m_FindDefs);
	q.Text(1, name).Text(2, version);
	while (q.Step()) {
		result.push_back({ q.ColText(0), std::string(name), static_cast<SymbolKind>(q.ColInt(1)),
			static_cast<uint32_t>(q.ColInt(2)), static_cast<uint32_t>(q.ColInt(3)), static_cast<uint32_t>(q.ColInt(4)), q.ColText(5) });
	}
	return result;
}

bool SymbolDb::NameExists(std::string_view name) {
	Use q(m_NameExists);
	return q.Text(1, name).Step();
}

std::vector<DefinitionLocation> SymbolDb::FileDefinitions(std::string_view version, std::string_view path) {
	std::vector<DefinitionLocation> result;
	Use q(m_FileDefs);
	q.Text(1, version).Text(2, path);
	while (q.Step()) {
		result.push_back({ std::string(path), q.ColText(0), static_cast<SymbolKind>(q.ColInt(1)),
			static_cast<uint32_t>(q.ColInt(2)), static_cast<uint32_t>(q.ColInt(3)), static_cast<uint32_t>(q.ColInt(4)), q.ColText(5) });
	}
	return result;
}
