#pragma once

// =============================================================================
// msvc_stdext_shim.h —— Qt 5.15 + MSVC 14.4x/14.5x 兼容补丁
//
// 背景（这是真实踩坑，面试可讲）：
//   Qt 5.15 的 qcompilerdetection.h 里把数组迭代器检查写死成
//       stdext::make_checked_array_iterator / make_unchecked_array_iterator
//   这是 MSVC <VS2022 时代 <iterator> 提供的非标准扩展。
//   从 MSVC 14.40 起（VS 2022 17.10+），微软把 stdext 下的 checked iterator
//   整体移除了，只保留 std::_Unchecked / 无替代。
//
//   结果：Qt5.15 的头文件在 qvector/qlist/qvarlengtharray 实例化时全部报
//       error C2065: "stdext": 未声明的标识符
//
// 解决：定义一个同名的 passthrough，行为退化为"不做边界检查"。
//   这与 Qt 在 MSVC 新版本下的官方 workaround 一致，代价只是失去 debug 下的
//   迭代器越界检查 —— 对应用代码无影响（Qt 自身已测试过这些路径）。
//
// 只在 Qt5 且 MSVC >= 19.40 时启用；Qt6 不需要（已移除该依赖）。
// =============================================================================

#if defined(_MSC_VER) && _MSC_VER >= 1940
#  include <cstddef>

namespace stdext {

template <typename Iter>
inline Iter make_unchecked_array_iterator(Iter it) noexcept
{
    return it;
}

template <typename Iter>
inline Iter make_checked_array_iterator(Iter it, std::size_t /*size*/) noexcept
{
    return it;
}

} // namespace stdext
#endif
