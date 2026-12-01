#pragma once

#include "Symbols.h"
#include "SourceProvider.h"
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct sqlite3;
struct sqlite3_stmt;

struct DefinitionLocation {
	std::string Path;
	std::string Name;
	SymbolKind Kind{};
	uint32_t Line{ 0 };
	uint32_t Column{ 0 };
	uint32_t EndLine{ 0 };
	std::string Scope;
};

struct PendingBlob {
	int64_t BlobId;
	SourceFile File;
};

//
// The index: one SQLite database per repository or folder.
//   versions  - a tag (or the folder's one version) and whether it's fully indexed
//   blobs     - file contents by key (git OID); definitions belong to a blob, so they're shared across versions
//   files     - version + path -> blob
//   names     - interned identifiers
//   defs      - definitions: name, blob, kind, position, scope (the struct of a member)
// One connection per thread; the indexer writes while the UI reads (WAL).
//
class SymbolDb {
public:
	SymbolDb() = default;
	~SymbolDb();
	SymbolDb(SymbolDb const&) = delete;
	SymbolDb& operator=(SymbolDb const&) = delete;

	bool Open(std::filesystem::path const& path);
	bool OpenInMemory();
	void Close();
	bool IsOpen() const noexcept { return m_Db != nullptr; }

	// %LOCALAPPDATA%\KernelBrowser\<name>-<hash>.db for a repository or folder
	static std::filesystem::path DefaultPathFor(std::string const& location);

	int64_t GetOrCreateVersion(std::string_view name);
	bool IsVersionIndexed(std::string_view name);
	void SetVersionIndexed(int64_t versionId, bool indexed);

	void BeginTransaction();
	void Commit();

	// Replaces the version's file list; returns the blobs not indexed yet (each once)
	std::vector<PendingBlob> RegisterFiles(int64_t versionId, std::vector<SourceFile> const& files);
	void StoreDefinitions(int64_t blobId, std::vector<SymbolDef> const& definitions);

	std::vector<DefinitionLocation> FindDefinitions(std::string_view version, std::string_view name);
	bool NameExists(std::string_view name);
	std::vector<DefinitionLocation> FileDefinitions(std::string_view version, std::string_view path);

private:
	bool Initialize();
	bool Exec(char const* sql);
	sqlite3_stmt* Prepare(char const* sql);
	void FinalizeStatements();
	int64_t InternName(std::string_view name);

	sqlite3* m_Db{ nullptr };
	std::unordered_map<std::string, int64_t> m_NameCache;
	std::unordered_map<std::string, sqlite3_stmt*> m_Statements;
	sqlite3_stmt* m_InsertName{ nullptr };
	sqlite3_stmt* m_SelectName{ nullptr };
	sqlite3_stmt* m_InsertDef{ nullptr };
	sqlite3_stmt* m_FindDefs{ nullptr };
	sqlite3_stmt* m_NameExists{ nullptr };
	sqlite3_stmt* m_FileDefs{ nullptr };
};
