#pragma once

#include "resource.h"
#include "Utf8.h"
#include <SymbolDb.h>
#include <WTLHelper.h>

//
// Index > Manage Indexes: the index databases (one per repository or folder), with their tree, versions, size and
// date; the selected ones can be deleted. The open tree's own index is deleted through the frame (which closes it
// and indexes again).
//
class CIndexesDlg : public CDialogImpl<CIndexesDlg>, public CDialogResize<CIndexesDlg> {
public:
	enum { IDD = IDD_INDEXES };

	// the open tree's index, and the trees the app knows of (to name the indexes that don't say whose they are)
	std::filesystem::path Current;
	std::vector<std::wstring> KnownLocations;
	// deletes the open tree's index (and indexes it again); false if it couldn't
	std::function<bool()> DeleteCurrent;

	BEGIN_MSG_MAP(CIndexesDlg)
		MESSAGE_HANDLER(WM_INITDIALOG, OnInitDialog)
		COMMAND_ID_HANDLER(IDC_INDEX_DELETE, OnDelete)
		COMMAND_ID_HANDLER(IDCANCEL, OnClose)
		NOTIFY_HANDLER(IDC_INDEX_LIST, LVN_ITEMCHANGED, OnSelectionChanged)
		CHAIN_MSG_MAP(CDialogResize<CIndexesDlg>)
	END_MSG_MAP()

	BEGIN_DLGRESIZE_MAP(CIndexesDlg)
		DLGRESIZE_CONTROL(IDC_INDEX_LIST, DLSZ_SIZE_X | DLSZ_SIZE_Y)
		DLGRESIZE_CONTROL(IDC_INDEX_TOTAL, DLSZ_MOVE_Y | DLSZ_SIZE_X)
		DLGRESIZE_CONTROL(IDC_INDEX_DELETE, DLSZ_MOVE_X | DLSZ_MOVE_Y)
		DLGRESIZE_CONTROL(IDCANCEL, DLSZ_MOVE_X | DLSZ_MOVE_Y)
	END_DLGRESIZE_MAP()

private:
	struct Entry {
		std::filesystem::path Path;
		std::wstring Tree, Versions, Modified;
		uint64_t Size{ 0 };
	};

	bool IsCurrent(std::filesystem::path const& path) const {
		std::error_code ec;
		return !Current.empty() && std::filesystem::equivalent(path, Current, ec);
	}

	static std::filesystem::path Folder() {
		return SymbolDb::DefaultPathFor("x").parent_path();
	}

	static uint64_t SizeOf(std::filesystem::path const& db) {
		uint64_t size = 0;
		for (auto suffix : { L"", L"-wal", L"-shm" }) {
			std::error_code ec;
			auto bytes = std::filesystem::file_size(db.wstring() + suffix, ec);
			if (!ec)
				size += bytes;
		}
		return size;
	}

	static std::wstring FormatSize(uint64_t bytes) {
		if (bytes >= 1024ull * 1024 * 1024)
			return std::format(L"{:.1f} GB", bytes / (1024.0 * 1024 * 1024));
		if (bytes >= 1024ull * 1024)
			return std::format(L"{:.0f} MB", bytes / (1024.0 * 1024));
		return std::format(L"{:.0f} KB", bytes / 1024.0);
	}

	void Fill() {
		m_Entries.clear();
		std::error_code ec;
		for (auto const& item : std::filesystem::directory_iterator(Folder(), ec)) {
			if (item.path().extension() != L".db")
				continue;
			Entry entry{ item.path() };
			entry.Size = SizeOf(item.path());
			auto info = SymbolDb::ReadInfo(item.path());
			// whose: what it says, else a known tree whose index it is
			if (info && !info->Location.empty())
				entry.Tree = ToWide(info->Location);
			else {
				for (auto const& location : KnownLocations)
					if (SymbolDb::DefaultPathFor(ToUtf8(location)) == item.path())
						entry.Tree = location;
			}
			if (entry.Tree.empty())
				entry.Tree = L"(" + item.path().stem().wstring() + L")";
			if (IsCurrent(item.path()))
				entry.Tree = L"(open)  " + entry.Tree;   // first: a long path is cut short
			if (info) {
				size_t shown = 0;
				for (auto const& [name, indexed] : info->Versions) {
					if (shown++ == 4) {
						entry.Versions += std::format(L", +{} more", info->Versions.size() - 4);
						break;
					}
					entry.Versions += (entry.Versions.empty() ? L"" : L", ") + ToWide(name) + (indexed ? L"" : L" (partly)");
				}
			}
			else
				entry.Versions = L"(can't be read)";
			auto time = std::chrono::clock_cast<std::chrono::system_clock>(item.last_write_time(ec));
			entry.Modified = std::format(L"{:%Y-%m-%d %H:%M}", std::chrono::current_zone()->to_local(std::chrono::floor<std::chrono::minutes>(time)));
			m_Entries.push_back(std::move(entry));
		}
		std::ranges::sort(m_Entries, std::greater{}, &Entry::Size);
		m_List.DeleteAllItems();
		uint64_t total = 0;
		for (int i = 0; i < static_cast<int>(m_Entries.size()); i++) {
			auto const& e = m_Entries[i];
			m_List.InsertItem(i, e.Tree.c_str());
			m_List.SetItemText(i, 1, e.Versions.c_str());
			m_List.SetItemText(i, 2, FormatSize(e.Size).c_str());
			m_List.SetItemText(i, 3, e.Modified.c_str());
			total += e.Size;
		}
		SetDlgItemText(IDC_INDEX_TOTAL, std::format(L"{} indexes, {} in {}", m_Entries.size(), FormatSize(total), Folder().wstring()).c_str());
		GetDlgItem(IDC_INDEX_DELETE).EnableWindow(FALSE);
	}

	LRESULT OnInitDialog(UINT, WPARAM, LPARAM, BOOL&) {
		DlgResize_Init(true, false);
		m_List = GetDlgItem(IDC_INDEX_LIST);
		m_List.SetExtendedListViewStyle(LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
		auto scale = [&](int value) { return ::MulDiv(value, ::GetDpiForWindow(m_hWnd), 96); };
		m_List.InsertColumn(0, L"Tree", LVCFMT_LEFT, scale(300));
		m_List.InsertColumn(1, L"Versions", LVCFMT_LEFT, scale(220));
		m_List.InsertColumn(2, L"Size", LVCFMT_RIGHT, scale(70));
		m_List.InsertColumn(3, L"Modified", LVCFMT_LEFT, scale(120));
		Fill();
		CenterWindow(GetParent());
		return TRUE;
	}

	LRESULT OnSelectionChanged(int, LPNMHDR, BOOL&) {
		GetDlgItem(IDC_INDEX_DELETE).EnableWindow(m_List.GetSelectedCount() > 0);
		return 0;
	}

	LRESULT OnDelete(WORD, WORD, HWND, BOOL&) {
		std::vector<Entry const*> selected;
		for (int i = m_List.GetNextItem(-1, LVNI_SELECTED); i >= 0; i = m_List.GetNextItem(i, LVNI_SELECTED))
			selected.push_back(&m_Entries[i]);
		if (selected.empty())
			return 0;
		bool current = std::ranges::any_of(selected, [&](Entry const* e) { return IsCurrent(e->Path); });
		auto question = std::format(L"Delete {} index{}?{}", selected.size(), selected.size() == 1 ? L"" : L"es",
			current ? L" The open tree's is indexed again." : L" A tree is indexed again when it's opened.");
		if (AtlMessageBox(m_hWnd, question.c_str(), IDR_MAINFRAME, MB_ICONQUESTION | MB_YESNO) != IDYES)
			return 0;
		std::wstring failed;
		for (auto e : selected) {
			if (IsCurrent(e->Path)) {
				if (!DeleteCurrent || !DeleteCurrent())
					failed += L"\n" + e->Tree;
				continue;
			}
			bool ok = true;
			for (auto suffix : { L"-wal", L"-shm", L"" }) {
				std::error_code ec;
				std::filesystem::remove(e->Path.wstring() + suffix, ec);
				ok = ok && !ec;
			}
			if (!ok)
				failed += L"\n" + e->Tree;
		}
		if (!failed.empty())
			AtlMessageBox(m_hWnd, (L"These couldn't be deleted (another Kernel Browser may have them open):" + failed).c_str(), IDR_MAINFRAME, MB_ICONWARNING);
		Fill();
		return 0;
	}

	LRESULT OnClose(WORD, WORD, HWND, BOOL&) {
		EndDialog(IDCANCEL);
		return 0;
	}

	CListViewCtrl m_List;
	std::vector<Entry> m_Entries;
};
