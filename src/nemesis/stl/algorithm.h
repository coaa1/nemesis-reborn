#pragma once

#include "memory.h"

namespace stl {

template<class T> inline void swap(T& a, T& b) { T saved(a); a = b; b = saved; }
template<class I, class J> inline void iter_swap(I a, J b) { stl::swap(*a, *b); }
template<class T> inline const T& min(const T& a, const T& b) { return b < a ? b : a; }
template<class T> inline const T& max(const T& a, const T& b) { return a < b ? b : a; }
template<class T, class Compare> inline const T& min(const T& a, const T& b, Compare compare) { return compare(b, a) ? b : a; }
template<class T, class Compare> inline const T& max(const T& a, const T& b, Compare compare) { return compare(a, b) ? b : a; }

template<class Input, class Output> inline Output copy(Input first, Input last, Output out) {
    for (; first != last; ++first, ++out) *out = *first;
    return out;
}
template<class T, class U> inline U* copy(const T* first, const T* last, U* out) {
    for (ptrdiff_t count = last - first; count > 0; --count) *out++ = *first++;
    return out;
}
// Words of one plain type move as bytes, the way the library moves them: the whole span between the two pointers.
template<class T> inline T* copy(const T* first, const T* last, T* out) {
    if (__is_class(T) || __is_union(T) || sizeof(T) != sizeof(unsigned)) {
        for (ptrdiff_t count = last - first; count > 0; --count) *out++ = *first++;
        return out;
    }
    size_t bytes = byte_distance(first, last);
    return static_cast<T*>(static_cast<void*>(static_cast<char*>(byte_move(out, first, bytes)) + bytes));
}
template<class T, class U> inline U* copy(T* first, T* last, U* out) {
    return stl::copy(static_cast<const T*>(first), static_cast<const T*>(last), out);
}
inline char* copy(const char* first, const char* last, char* out) {
    if (first == last) return out;
    size_t count = byte_distance(first, last);
    return static_cast<char*>(byte_move(out, first, count)) + count;
}
inline char* copy(char* first, char* last, char* out) {
    return stl::copy(static_cast<const char*>(first), static_cast<const char*>(last), out);
}
template<class Input, class Output> inline Output copy_backward(Input first, Input last, Output out) {
    while (first != last) *--out = *--last;
    return out;
}
template<class T, class U> inline U* copy_backward(const T* first, const T* last, U* out) {
    for (ptrdiff_t count = last - first; count > 0; --count) *--out = *--last;
    return out;
}
template<class T, class U> inline U* copy_backward(T* first, T* last, U* out) {
    return stl::copy_backward(static_cast<const T*>(first), static_cast<const T*>(last), out);
}
inline char* copy_backward(const char* first, const char* last, char* out) {
    ptrdiff_t count = last - first;
    return count > 0 ? static_cast<char*>(byte_move(out - count, first, count)) : out;
}
inline char* copy_backward(char* first, char* last, char* out) {
    return stl::copy_backward(static_cast<const char*>(first), static_cast<const char*>(last), out);
}
template<class I, class T> inline void fill(I first, I last, const T& value) {
    for (; first != last; ++first) *first = value;
}
template<class I, class Size, class T> inline I fill_n(I out, Size count, const T& value) {
    for (; count > 0; --count, ++out) *out = value;
    return out;
}
namespace detail {
template<class I, class T> inline I find(I first, I last, const T& value, input_iterator_tag) {
    while (first != last && !(*first == value)) ++first;
    return first;
}
template<class I, class T> inline I find(I first, I last, const T& value, random_access_iterator_tag) {
    for (typename iterator_traits<I>::difference_type rounds = (last - first) >> 2; rounds > 0; --rounds) {
        if (*first == value) return first;
        ++first;
        if (*first == value) return first;
        ++first;
        if (*first == value) return first;
        ++first;
        if (*first == value) return first;
        ++first;
    }
    switch (last - first) {
    case 3:
        if (*first == value) return first;
        ++first;
    case 2:
        if (*first == value) return first;
        ++first;
    case 1:
        if (*first == value) return first;
    default:
        return last;
    }
}
}
template<class I, class T> inline I find(I first, I last, const T& value) {
    return detail::find(first, last, value, typename iterator_traits<I>::iterator_category());
}
template<class T, class U> inline T* find(T* first, T* last, const U& value) {
    for (ptrdiff_t count = last - first; count > 0; --count, ++first) if (*first == value) return first;
    return last;
}
template<class I, class Predicate> inline I find_if(I first, I last, Predicate predicate) {
    while (first != last && !predicate(*first)) ++first;
    return first;
}
template<class I, class T> inline typename iterator_traits<I>::difference_type count(I first, I last, const T& value) {
    typename iterator_traits<I>::difference_type result = 0;
    for (; first != last; ++first) if (*first == value) ++result;
    return result;
}
template<class I, class Predicate> inline typename iterator_traits<I>::difference_type count_if(I first, I last, Predicate predicate) {
    typename iterator_traits<I>::difference_type result = 0;
    for (; first != last; ++first) if (predicate(*first)) ++result;
    return result;
}
template<class I, class Function> inline Function for_each(I first, I last, Function function) {
    for (; first != last; ++first) function(*first);
    return function;
}
template<class I, class J> inline bool equal(I first, I last, J other) {
    for (; first != last; ++first, ++other) if (!(*first == *other)) return false;
    return true;
}
template<class I, class J, class Predicate> inline bool equal(I first, I last, J other, Predicate predicate) {
    for (; first != last; ++first, ++other) if (!predicate(*first, *other)) return false;
    return true;
}
template<class I, class J, class Compare> inline bool lexicographical_compare(I first, I last, J other, J other_end, Compare compare) {
    for (; first != last && other != other_end; ++first, ++other) {
        if (compare(*first, *other)) return true;
        if (compare(*other, *first)) return false;
    }
    return first == last && other != other_end;
}
template<class I, class J> inline bool lexicographical_compare(I first, I last, J other, J other_end) {
    return stl::lexicographical_compare(first, last, other, other_end, detail::operator_less());
}
template<class I, class J> inline pair<I, J> mismatch(I first, I last, J other) {
    while (first != last && *first == *other) { ++first; ++other; }
    return pair<I, J>(first, other);
}
template<class I, class T, class Compare> inline I lower_bound(I first, I last, const T& value, Compare compare) {
    typename iterator_traits<I>::difference_type count = stl::distance(first, last);
    while (count > 0) {
        typename iterator_traits<I>::difference_type half = count / 2;
        I middle = first;
        stl::advance(middle, half);
        if (compare(*middle, value)) { first = ++middle; count -= half + 1; }
        else count = half;
    }
    return first;
}
template<class I, class T> inline I lower_bound(I first, I last, const T& value) {
    return stl::lower_bound(first, last, value, detail::operator_less());
}
template<class I, class T, class Compare> inline I upper_bound(I first, I last, const T& value, Compare compare) {
    typename iterator_traits<I>::difference_type count = stl::distance(first, last);
    while (count > 0) {
        typename iterator_traits<I>::difference_type half = count / 2;
        I middle = first;
        stl::advance(middle, half);
        if (!compare(value, *middle)) { first = ++middle; count -= half + 1; }
        else count = half;
    }
    return first;
}
template<class I, class T> inline I upper_bound(I first, I last, const T& value) {
    return stl::upper_bound(first, last, value, detail::operator_less());
}
template<class I, class T, class Compare> inline pair<I, I> equal_range(I first, I last, const T& value, Compare compare) {
    I lower = stl::lower_bound(first, last, value, compare);
    return pair<I, I>(lower, stl::upper_bound(lower, last, value, compare));
}
template<class I, class T> inline pair<I, I> equal_range(I first, I last, const T& value) {
    return stl::equal_range(first, last, value, detail::operator_less());
}
template<class I, class T, class Compare> inline bool binary_search(I first, I last, const T& value, Compare compare) {
    first = stl::lower_bound(first, last, value, compare);
    return first != last && !compare(value, *first);
}
template<class I, class T> inline bool binary_search(I first, I last, const T& value) {
    return stl::binary_search(first, last, value, detail::operator_less());
}

namespace detail {
template<class I, class D, class T, class Compare> inline void push_heap(I first, D hole, D top, T value, Compare compare) {
    D parent = (hole - 1) / 2;
    while (hole > top && compare(first[parent], value)) {
        first[hole] = first[parent];
        hole = parent;
        parent = (hole - 1) / 2;
    }
    first[hole] = value;
}
template<class I, class D, class T, class Compare> inline void adjust_heap(I first, D hole, D count, T value, Compare compare) {
    D top = hole;
    D child = hole * 2 + 2;
    while (child < count) {
        if (compare(first[child], first[child - 1])) --child;
        first[hole] = first[child];
        hole = child;
        child = hole * 2 + 2;
    }
    if (child == count) { first[hole] = first[child - 1]; hole = child - 1; }
    detail::push_heap(first, hole, top, value, compare);
}
template<class I, class T, class Compare> inline void pop_heap(I first, I last, I result, T value, Compare compare) {
    *result = *first;
    detail::adjust_heap(first, typename iterator_traits<I>::difference_type(0), last - first, value, compare);
}
}
template<class I, class Compare> inline void push_heap(I first, I last, Compare compare) {
    if (last - first > 1)
        detail::push_heap(first, last - first - 1, typename iterator_traits<I>::difference_type(0), *(last - 1), compare);
}
template<class I> inline void push_heap(I first, I last) { stl::push_heap(first, last, less<typename iterator_traits<I>::value_type>()); }
template<class I, class Compare> inline void pop_heap(I first, I last, Compare compare) {
    if (last - first > 1) { --last; detail::pop_heap(first, last, last, *last, compare); }
}
template<class I> inline void pop_heap(I first, I last) { stl::pop_heap(first, last, less<typename iterator_traits<I>::value_type>()); }
template<class I, class Compare> inline void make_heap(I first, I last, Compare compare) {
    typedef typename iterator_traits<I>::difference_type D;
    D count = last - first;
    if (count < 2) return;
    D parent = (count - 2) / 2;
    for (;;) {
        detail::adjust_heap(first, parent, count, typename iterator_traits<I>::value_type(first[parent]), compare);
        if (parent == 0) return;
        --parent;
    }
}
template<class I> inline void make_heap(I first, I last) { stl::make_heap(first, last, less<typename iterator_traits<I>::value_type>()); }
template<class I, class Compare> inline void sort_heap(I first, I last, Compare compare) {
    while (last - first > 1) { stl::pop_heap(first, last, compare); --last; }
}
template<class I> inline void sort_heap(I first, I last) { stl::sort_heap(first, last, less<typename iterator_traits<I>::value_type>()); }

namespace detail {
enum { sort_threshold = 16 };
template<class I, class T, class Compare> inline void unguarded_linear_insert(I last, T value, Compare compare) {
    I previous = last;
    --previous;
    while (compare(value, *previous)) { *last = *previous; last = previous; --previous; }
    *last = value;
}
template<class I, class Compare> inline void insertion_sort(I first, I last, Compare compare) {
    if (first == last) return;
    for (I current = first + 1; current != last; ++current) {
        typename iterator_traits<I>::value_type value(*current);
        if (compare(value, *first)) { stl::copy_backward(first, current, current + 1); *first = value; }
        else detail::unguarded_linear_insert(current, value, compare);
    }
}
template<class I, class Compare> inline void unguarded_insertion_sort(I first, I last, Compare compare) {
    for (; first != last; ++first) detail::unguarded_linear_insert(first, typename iterator_traits<I>::value_type(*first), compare);
}
template<class T, class Compare> inline const T& median(const T& a, const T& b, const T& c, Compare compare) {
    if (compare(a, b)) return compare(b, c) ? b : compare(a, c) ? c : a;
    return compare(a, c) ? a : compare(b, c) ? c : b;
}
template<class I, class T, class Compare> inline I partition(I first, I last, T pivot, Compare compare) {
    for (;;) {
        while (compare(*first, pivot)) ++first;
        --last;
        while (compare(pivot, *last)) --last;
        if (!(first < last)) return first;
        stl::iter_swap(first, last);
        ++first;
    }
}
template<class I, class Compare> inline void introsort_loop(I first, I last, int depth, Compare compare) {
    while (last - first > sort_threshold) {
        if (depth == 0) { stl::make_heap(first, last, compare); stl::sort_heap(first, last, compare); return; }
        --depth;
        typename iterator_traits<I>::value_type pivot(detail::median(*first, first[(last - first) / 2], *(last - 1), compare));
        I cut = detail::partition(first, last, pivot, compare);
        detail::introsort_loop(cut, last, depth, compare);
        last = cut;
    }
}
template<class I, class Compare> inline void final_insertion_sort(I first, I last, Compare compare) {
    if (last - first > sort_threshold) {
        detail::insertion_sort(first, first + sort_threshold, compare);
        detail::unguarded_insertion_sort(first + sort_threshold, last, compare);
    } else detail::insertion_sort(first, last, compare);
}
}
template<class I, class Compare> inline void sort(I first, I last, Compare compare) {
    if (first == last) return;
    int depth = 0;
    for (ptrdiff_t count = last - first; count != 1; count >>= 1) ++depth;
    detail::introsort_loop(first, last, depth * 2, compare);
    detail::final_insertion_sort(first, last, compare);
}
template<class I> inline void sort(I first, I last) { stl::sort(first, last, less<typename iterator_traits<I>::value_type>()); }
template<class I, class Compare> inline void partial_sort(I first, I middle, I last, Compare compare) {
    if (first == middle) return;
    stl::make_heap(first, middle, compare);
    for (I current = middle; current != last; ++current)
        if (compare(*current, *first)) detail::pop_heap(first, middle, current, *current, compare);
    stl::sort_heap(first, middle, compare);
}
template<class I> inline void partial_sort(I first, I middle, I last) {
    stl::partial_sort(first, middle, last, less<typename iterator_traits<I>::value_type>());
}
template<class I> inline void reverse(I first, I last) {
    while (first != last) { --last; if (first == last) return; stl::iter_swap(first, last); ++first; }
}
template<class I, class T> inline I remove(I first, I last, const T& value) {
    first = stl::find(first, last, value);
    if (first == last) return first;
    I out = first;
    while (++first != last) if (!(*first == value)) *out++ = *first;
    return out;
}
template<class I, class Predicate> inline I remove_if(I first, I last, Predicate predicate) {
    first = stl::find_if(first, last, predicate);
    if (first == last) return first;
    I out = first;
    while (++first != last) if (!predicate(*first)) *out++ = *first;
    return out;
}
template<class I> inline I unique(I first, I last) {
    if (first == last) return last;
    I out = first;
    while (++first != last) if (!(*out == *first)) *++out = *first;
    return ++out;
}
template<class I, class O, class Function> inline O transform(I first, I last, O out, Function function) {
    for (; first != last; ++first, ++out) *out = function(*first);
    return out;
}

} // namespace stl
