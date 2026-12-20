#include "pch.h"
#include "KernelMacros.h"

namespace {
	using namespace std::string_view_literals;

	constexpr std::string_view Annotations[] = {
		"__init"sv, "__exit"sv, "__initdata"sv, "__exitdata"sv, "__initconst"sv, "__refdata"sv, "__ref"sv,
		"__meminit"sv, "__meminitdata"sv, "__devinit"sv, "__cpuinit"sv, "__head"sv,
		"__user"sv, "__kernel"sv, "__iomem"sv, "__percpu"sv, "__rcu"sv, "__force"sv, "__nocast"sv, "__bitwise"sv,
		"__safe"sv, "__private"sv, "__must_hold"sv, "__acquires"sv, "__releases"sv,
		"__must_check"sv, "__always_inline"sv, "__noinline"sv, "noinline"sv, "inline"sv, "__inline"sv, "__inline__"sv,
		"__cold"sv, "__hot"sv, "__pure"sv, "__const"sv, "__malloc"sv, "__weak"sv, "__used"sv, "__maybe_unused"sv,
		"__always_unused"sv, "__packed"sv, "__visible"sv, "__noreturn"sv, "__noclone"sv, "__naked"sv,
		"__read_mostly"sv, "__ro_after_init"sv, "__cacheline_aligned"sv, "__cacheline_aligned_in_smp"sv,
		"____cacheline_aligned"sv, "____cacheline_aligned_in_smp"sv, "____cacheline_internodealigned_in_smp"sv,
		"__randomize_layout"sv, "__no_randomize_layout"sv, "randomized_struct_fields_start"sv,
		"randomized_struct_fields_end"sv, "__latent_entropy"sv, "__nocfi"sv, "__noscs"sv, "__no_kcsan"sv,
		"__no_sanitize_address"sv, "__no_kasan_or_inline"sv, "__no_stack_protector"sv,
		"notrace"sv, "noinstr"sv, "asmlinkage"sv, "__sched"sv, "__lockfunc"sv, "__kprobes"sv, "nokprobe_inline"sv,
		"__irq_entry"sv, "__softirq_entry"sv, "__flatten"sv, "__fastcall"sv, "__noendbr"sv, "__counted_by_ptr"sv,
		"__nonstring"sv, "__randomize"sv, "__deprecated"sv, "__attribute_const__"sv, "__no_sanitize_or_inline"sv,
		"__restrict"sv, "__restrict__"sv, "__extension__"sv, "__unused"sv,
		"__ATTR_RO"sv,
	};

	constexpr std::string_view FunctionLikeAnnotations[] = {
		"__attribute__"sv, "__attribute"sv, "__aligned"sv, "__section"sv, "__printf"sv, "__scanf"sv,
		"__alias"sv, "__counted_by"sv, "__counted_by_le"sv, "__counted_by_be"sv, "__sized_by"sv,
		"__diagnose_as"sv, "__malloc_like"sv, "__assume_aligned"sv, "__alloc_size"sv, "__realloc_size"sv,
		"__cleanup"sv, "__free"sv, "__guarded_by"sv, "__pt_guarded_by"sv, "__must_hold"sv, "__acquires"sv,
		"__releases"sv, "__cond_acquires"sv, "__cond_lock"sv, "__nocapture"sv, "__ADDRESSABLE"sv,
		"__uapi_counted_by"sv,
		"EXPORT_SYMBOL"sv, "EXPORT_SYMBOL_GPL"sv, "EXPORT_SYMBOL_NS"sv, "EXPORT_SYMBOL_NS_GPL"sv,
		"EXPORT_SYMBOL_FOR_MODULES"sv, "EXPORT_PER_CPU_SYMBOL"sv, "EXPORT_PER_CPU_SYMBOL_GPL"sv,
		"EXPORT_TRACEPOINT_SYMBOL"sv, "EXPORT_TRACEPOINT_SYMBOL_GPL"sv, "EXPORT_STATIC_CALL"sv,
		"EXPORT_STATIC_CALL_GPL"sv,
		"MODULE_LICENSE"sv, "MODULE_AUTHOR"sv, "MODULE_DESCRIPTION"sv, "MODULE_ALIAS"sv, "MODULE_VERSION"sv,
		"MODULE_FIRMWARE"sv, "MODULE_IMPORT_NS"sv, "MODULE_DEVICE_TABLE"sv, "MODULE_SOFTDEP"sv,
		"MODULE_PARM_DESC"sv, "module_param"sv, "module_param_named"sv, "module_param_array"sv,
		"module_init"sv, "module_exit"sv, "core_initcall"sv, "postcore_initcall"sv, "arch_initcall"sv,
		"subsys_initcall"sv, "fs_initcall"sv, "rootfs_initcall"sv, "device_initcall"sv, "late_initcall"sv,
		"late_initcall_sync"sv, "early_initcall"sv, "pure_initcall"sv, "console_initcall"sv, "__setup"sv,
		"early_param"sv, "NOKPROBE_SYMBOL"sv, "ALLOW_ERROR_INJECTION"sv, "STACK_FRAME_NON_STANDARD"sv,
		"BUILD_BUG_ON"sv, "static_assert"sv, "_Static_assert"sv,
		"module_platform_driver"sv, "module_pci_driver"sv, "module_usb_driver"sv, "module_i2c_driver"sv,
		"module_spi_driver"sv, "builtin_platform_driver"sv,
	};

	using KernelMacros::DefinerRule;

	constexpr DefinerRule Definers[] = {
		{ "SYSCALL_DEFINE0"sv, 0, SymbolKind::Function, "sys_"sv, true },
		{ "SYSCALL_DEFINE1"sv, 0, SymbolKind::Function, "sys_"sv, true },
		{ "SYSCALL_DEFINE2"sv, 0, SymbolKind::Function, "sys_"sv, true },
		{ "SYSCALL_DEFINE3"sv, 0, SymbolKind::Function, "sys_"sv, true },
		{ "SYSCALL_DEFINE4"sv, 0, SymbolKind::Function, "sys_"sv, true },
		{ "SYSCALL_DEFINE5"sv, 0, SymbolKind::Function, "sys_"sv, true },
		{ "SYSCALL_DEFINE6"sv, 0, SymbolKind::Function, "sys_"sv, true },
		{ "COMPAT_SYSCALL_DEFINE0"sv, 0, SymbolKind::Function, "compat_sys_"sv, true },
		{ "COMPAT_SYSCALL_DEFINE1"sv, 0, SymbolKind::Function, "compat_sys_"sv, true },
		{ "COMPAT_SYSCALL_DEFINE2"sv, 0, SymbolKind::Function, "compat_sys_"sv, true },
		{ "COMPAT_SYSCALL_DEFINE3"sv, 0, SymbolKind::Function, "compat_sys_"sv, true },
		{ "COMPAT_SYSCALL_DEFINE4"sv, 0, SymbolKind::Function, "compat_sys_"sv, true },
		{ "COMPAT_SYSCALL_DEFINE5"sv, 0, SymbolKind::Function, "compat_sys_"sv, true },
		{ "COMPAT_SYSCALL_DEFINE6"sv, 0, SymbolKind::Function, "compat_sys_"sv, true },
		// a 64-bit kernel's 32-bit calls (x86's and powerpc's): COMPAT_SYSCALL_DEFINEn there
		{ "SYSCALL32_DEFINE0"sv, 0, SymbolKind::Function, "compat_sys_"sv, true },
		{ "SYSCALL32_DEFINE1"sv, 0, SymbolKind::Function, "compat_sys_"sv, true },
		{ "SYSCALL32_DEFINE2"sv, 0, SymbolKind::Function, "compat_sys_"sv, true },
		{ "SYSCALL32_DEFINE3"sv, 0, SymbolKind::Function, "compat_sys_"sv, true },
		{ "SYSCALL32_DEFINE4"sv, 0, SymbolKind::Function, "compat_sys_"sv, true },
		{ "SYSCALL32_DEFINE5"sv, 0, SymbolKind::Function, "compat_sys_"sv, true },
		{ "SYSCALL32_DEFINE6"sv, 0, SymbolKind::Function, "compat_sys_"sv, true },
		{ "PPC32_SYSCALL_DEFINE1"sv, 0, SymbolKind::Function, "compat_sys_"sv, true },
		{ "PPC32_SYSCALL_DEFINE2"sv, 0, SymbolKind::Function, "compat_sys_"sv, true },
		{ "PPC32_SYSCALL_DEFINE3"sv, 0, SymbolKind::Function, "compat_sys_"sv, true },
		{ "PPC32_SYSCALL_DEFINE4"sv, 0, SymbolKind::Function, "compat_sys_"sv, true },
		{ "PPC32_SYSCALL_DEFINE5"sv, 0, SymbolKind::Function, "compat_sys_"sv, true },
		{ "PPC32_SYSCALL_DEFINE6"sv, 0, SymbolKind::Function, "compat_sys_"sv, true },
		{ "DEFINE_MUTEX"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_SPINLOCK"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_RAW_SPINLOCK"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_RWLOCK"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_SEQLOCK"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_SEMAPHORE"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DECLARE_RWSEM"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_RWSEM"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_STATIC_SRCU"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_SRCU"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_PERCPU_RWSEM"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_STATIC_PERCPU_RWSEM"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "LIST_HEAD"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "HLIST_HEAD"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "LLIST_HEAD"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_IDA"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_IDR"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_XARRAY"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_XARRAY_ALLOC"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_XARRAY_ALLOC1"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DECLARE_WAIT_QUEUE_HEAD"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DECLARE_BITMAP"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DECLARE_COMPLETION"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DECLARE_WORK"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DECLARE_DELAYED_WORK"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DECLARE_TASKLET"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_TIMER"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_RATELIMIT_STATE"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_STATIC_KEY_TRUE"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_STATIC_KEY_FALSE"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_STATIC_KEY_TRUE_RO"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_STATIC_KEY_FALSE_RO"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_STATIC_CALL"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_STATIC_CALL_NULL"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_STATIC_CALL_RET0"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_PER_CPU"sv, 1, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_PER_CPU_SHARED_ALIGNED"sv, 1, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_PER_CPU_ALIGNED"sv, 1, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_PER_CPU_PAGE_ALIGNED"sv, 1, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_PER_CPU_READ_MOSTLY"sv, 1, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_PER_CPU_DECRYPTED"sv, 1, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_PER_CPU_FIRST"sv, 1, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_PER_CPU_HOT"sv, 1, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_PER_CPU_CACHE_HOT"sv, 1, SymbolKind::Variable, ""sv, true },
		{ "DECLARE_PER_CPU"sv, 1, SymbolKind::Declaration, ""sv, true },
		{ "DECLARE_PER_CPU_SHARED_ALIGNED"sv, 1, SymbolKind::Declaration, ""sv, true },
		{ "DECLARE_PER_CPU_READ_MOSTLY"sv, 1, SymbolKind::Declaration, ""sv, true },
		{ "DECLARE_PER_CPU_ALIGNED"sv, 1, SymbolKind::Declaration, ""sv, true },
		{ "DECLARE_PER_CPU_PAGE_ALIGNED"sv, 1, SymbolKind::Declaration, ""sv, true },
		{ "DECLARE_PER_CPU_CACHE_HOT"sv, 1, SymbolKind::Declaration, ""sv, true },
		{ "DECLARE_PER_CPU_DECRYPTED"sv, 1, SymbolKind::Declaration, ""sv, true },
		{ "TRACE_EVENT"sv, 0, SymbolKind::Function, "trace_"sv, true },
		{ "DEFINE_EVENT"sv, 1, SymbolKind::Function, "trace_"sv, true },
		{ "DECLARE_EVENT_CLASS"sv, 0, SymbolKind::Struct, "trace_event_raw_"sv, true },
		{ "DECLARE_TRACEPOINT"sv, 0, SymbolKind::Variable, "__tracepoint_"sv, true },
		{ "DEFINE_GUARD"sv, 0, SymbolKind::Struct, "class_"sv, true },
		{ "DEFINE_LOCK_GUARD_0"sv, 0, SymbolKind::Struct, "class_"sv, true },
		{ "DEFINE_LOCK_GUARD_1"sv, 0, SymbolKind::Struct, "class_"sv, true },
		{ "DEFINE_FREE"sv, 0, SymbolKind::Function, "__free_"sv, true },
		{ "DEFINE_SHOW_ATTRIBUTE"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_SIMPLE_ATTRIBUTE"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_DEBUGFS_ATTRIBUTE"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEVICE_ATTR"sv, 0, SymbolKind::Variable, "dev_attr_"sv, true },
		{ "DEVICE_ATTR_RO"sv, 0, SymbolKind::Variable, "dev_attr_"sv, true },
		{ "DEVICE_ATTR_RW"sv, 0, SymbolKind::Variable, "dev_attr_"sv, true },
		{ "DEVICE_ATTR_WO"sv, 0, SymbolKind::Variable, "dev_attr_"sv, true },
		{ "DRIVER_ATTR_RO"sv, 0, SymbolKind::Variable, "driver_attr_"sv, true },
		{ "DRIVER_ATTR_RW"sv, 0, SymbolKind::Variable, "driver_attr_"sv, true },
		{ "DRIVER_ATTR_WO"sv, 0, SymbolKind::Variable, "driver_attr_"sv, true },
		{ "BUS_ATTR_RO"sv, 0, SymbolKind::Variable, "bus_attr_"sv, true },
		{ "BUS_ATTR_RW"sv, 0, SymbolKind::Variable, "bus_attr_"sv, true },
		{ "BUS_ATTR_WO"sv, 0, SymbolKind::Variable, "bus_attr_"sv, true },
		{ "CLASS_ATTR_RO"sv, 0, SymbolKind::Variable, "class_attr_"sv, true },
		{ "CLASS_ATTR_RW"sv, 0, SymbolKind::Variable, "class_attr_"sv, true },
		{ "CLASS_ATTR_WO"sv, 0, SymbolKind::Variable, "class_attr_"sv, true },
		{ "ATTRIBUTE_GROUPS"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "PAGEFLAG"sv, 0, SymbolKind::Function, "Page"sv, true },
		{ "DEFINE_IRQ_WORK"sv, 0, SymbolKind::Variable, ""sv, true },
		{ "DEFINE_WAIT_BIT"sv, 0, SymbolKind::Variable, ""sv, false },
	};

	template<size_t N>
	std::unordered_set<std::string_view> MakeSet(std::string_view const (&items)[N]) {
		return std::unordered_set<std::string_view>(std::begin(items), std::end(items));
	}

	std::unordered_set<std::string_view> const& AnnotationSet() {
		static auto const set = MakeSet(Annotations);
		return set;
	}

	std::unordered_set<std::string_view> const& FunctionLikeSet() {
		static auto const set = MakeSet(FunctionLikeAnnotations);
		return set;
	}

	std::unordered_map<std::string_view, DefinerRule const*> const& DefinerMap() {
		static auto const map = [] {
			std::unordered_map<std::string_view, DefinerRule const*> m;
			for (auto const& rule : Definers)
				m.emplace(rule.Macro, &rule);
			return m;
		}();
		return map;
	}
}

bool KernelMacros::IsAnnotation(std::string_view name) noexcept {
	return AnnotationSet().contains(name);
}

bool KernelMacros::IsFunctionLikeAnnotation(std::string_view name) noexcept {
	return FunctionLikeSet().contains(name);
}

KernelMacros::DefinerRule const* KernelMacros::FindDefiner(std::string_view name) noexcept {
	auto const& map = DefinerMap();
	auto it = map.find(name);
	return it == map.end() ? nullptr : it->second;
}
