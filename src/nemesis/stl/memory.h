#pragma once

inline void* operator new(unsigned int, void* p) { return p; }
inline void operator delete(void*, void*) {}
extern "C" void* __cdecl memmove(void*, const void*, unsigned int);
extern "C" void* __cdecl memset(void*, int, unsigned int);
extern "C" int __cdecl memcmp(const void*, const void*, unsigned int);
extern "C" unsigned int __cdecl strlen(const char*);

namespace stl {
typedef unsigned int size_t;
typedef int ptrdiff_t;
struct pool_block { pool_block* next; };
enum {
    pool_alignment = 8,
    pool_limit = 128,
    pool_batch = 20,
    pool_class_count = pool_limit / pool_alignment,
    pool_growth_shift = 4
};
extern "C" {
    extern pool_block* stl_pool_free_lists[pool_class_count];
    extern size_t stl_pool_heap_size;
    extern unsigned char* stl_pool_chunk_begin;
    extern unsigned char* stl_pool_chunk_end;
    void* __cdecl stl_operator_new(size_t);
    void* __cdecl stl_operator_delete(void*);
}
inline size_t round_pool_size(size_t n) { return (n + pool_alignment - 1) & ~(pool_alignment - 1); }
inline size_t pool_index(size_t n) { return (n - 1) / pool_alignment; }
inline size_t address_value(const void* p) { return reinterpret_cast<size_t>(p); }
inline size_t pointer_value(const void* p) { return address_value(p); }
inline size_t byte_distance(const void* a, const void* b) { return address_value(b) - address_value(a); }
inline void* byte_move(void* d, const void* s, size_t n) { return n ? ::memmove(d, s, n) : d; }
inline void* byte_fill(void* d, int c, size_t n) { return n ? ::memset(d, c, n) : d; }
inline int byte_compare(const void* a, const void* b, size_t n) { return n ? ::memcmp(a, b, n) : 0; }
inline size_t string_length(const char* p) { return ::strlen(p); }
inline pool_block** recycle_block(void* p, size_t n) {
    pool_block** head = stl_pool_free_lists + pool_index(n);
    pool_block* block = static_cast<pool_block*>(p);
    block->next = *head;
    *head = block;
    return head;
}
inline void* allocate_chunk(size_t size, size_t& count) {
    for (;;) {
        unsigned char* start = stl_pool_chunk_begin;
        size_t available = byte_distance(start, stl_pool_chunk_end);
        size_t requested = size * count;
        if (available >= requested) { stl_pool_chunk_begin = start + requested; return start; }
        if (available >= size) {
            count = available / size;
            stl_pool_chunk_begin = start + size * count;
            return start;
        }
        size_t acquired = requested * 2 + round_pool_size(stl_pool_heap_size >> pool_growth_shift);
        if (available) recycle_block(start, available);
        start = static_cast<unsigned char*>(stl_operator_new(acquired));
        stl_pool_chunk_begin = start;
        bool recycled = false;
        if (!start) {
            for (size_t candidate = size; candidate <= pool_limit; candidate += pool_alignment) {
                pool_block** head = stl_pool_free_lists + pool_index(candidate);
                if (*head) {
                    pool_block* block = *head;
                    *head = block->next;
                    start = reinterpret_cast<unsigned char*>(block);
                    stl_pool_chunk_begin = start;
                    stl_pool_chunk_end = start + candidate;
                    recycled = true;
                    break;
                }
            }
            if (!recycled) {
                stl_pool_chunk_end = 0;
                start = static_cast<unsigned char*>(stl_operator_new(acquired));
                stl_pool_chunk_begin = start;
            }
        }
        if (!recycled) { stl_pool_heap_size += acquired; stl_pool_chunk_end = start + acquired; }
    }
}
inline void* refill_pool(size_t bytes) {
    size_t size = round_pool_size(bytes), count = pool_batch;
    unsigned char* chunk = static_cast<unsigned char*>(allocate_chunk(size, count));
    if (count == 1) return chunk;
    pool_block* current = reinterpret_cast<pool_block*>(chunk + size);
    stl_pool_free_lists[pool_index(size)] = current;
    for (size_t i = 1; i != count - 1; ++i) {
        pool_block* next = reinterpret_cast<pool_block*>(reinterpret_cast<unsigned char*>(current) + size);
        current->next = next;
        current = next;
    }
    current->next = 0;
    return chunk;
}
inline void* allocate_small_bytes(size_t bytes) {
    pool_block** head = stl_pool_free_lists + pool_index(bytes);
    if (!*head) return refill_pool(bytes);
    pool_block* block = *head;
    *head = block->next;
    return block;
}
inline void* allocate_bytes(size_t bytes) {
    return bytes > pool_limit ? stl_operator_new(bytes) : allocate_small_bytes(bytes);
}
inline void* deallocate_bytes(void* p, size_t bytes) {
    if (!p) return 0;
    if (bytes > pool_limit) return stl_operator_delete(p);
    return recycle_block(p, bytes);
}
template<class T> struct is_plain { enum { value = __is_pod(T) }; };
template<bool B, class T = void> struct enable_if {};
template<class T> struct enable_if<true, T> { typedef T type; };
template<class T> struct is_integral { enum { value = false }; };
template<> struct is_integral<bool> { enum { value = true }; };
template<> struct is_integral<char> { enum { value = true }; };
template<> struct is_integral<signed char> { enum { value = true }; };
template<> struct is_integral<unsigned char> { enum { value = true }; };
template<> struct is_integral<short> { enum { value = true }; };
template<> struct is_integral<unsigned short> { enum { value = true }; };
template<> struct is_integral<int> { enum { value = true }; };
template<> struct is_integral<unsigned int> { enum { value = true }; };
template<> struct is_integral<long> { enum { value = true }; };
template<> struct is_integral<unsigned long> { enum { value = true }; };
template<> struct is_integral<wchar_t> { enum { value = true }; };
template<class T, class U> inline void construct(T* p, const U& value) { if (p) ::new (static_cast<void*>(p)) T(value); }
template<class T> inline void construct(T* p) { if (p) ::new (static_cast<void*>(p)) T(); }
template<class T> inline void destroy(T* p) { p->~T(); }
template<class I> inline void destroy(I first, I last) { for (; first != last; ++first) stl::destroy(&*first); }
template<class T> class allocator {
public:
    typedef T value_type;
    typedef T* pointer;
    typedef const T* const_pointer;
    typedef T& reference;
    typedef const T& const_reference;
    typedef stl::size_t size_type;
    typedef stl::ptrdiff_t difference_type;
    template<class U> struct rebind { typedef allocator<U> other; };
    allocator() {}
    template<class U> allocator(const allocator<U>&) {}
    pointer address(reference v) const { return &v; }
    const_pointer address(const_reference v) const { return &v; }
    pointer allocate(size_type n, const void* = 0) { return n ? static_cast<pointer>(allocate_bytes(n * sizeof(T))) : 0; }
    void deallocate(pointer p, size_type n) { deallocate_bytes(p, n * sizeof(T)); }
    void construct(pointer p, const_reference v) { stl::construct(p, v); }
    void destroy(pointer p) { stl::destroy(p); }
    size_type max_size() const { return size_type(-1) / sizeof(T); }
};
template<class T, class U> inline bool operator==(const allocator<T>&, const allocator<U>&) { return true; }
template<class T, class U> inline bool operator!=(const allocator<T>&, const allocator<U>&) { return false; }
template<> class allocator<void> {
public:
    typedef void value_type;
    typedef void* pointer;
    typedef const void* const_pointer;
    typedef stl::size_t size_type;
    typedef stl::ptrdiff_t difference_type;
    template<class U> struct rebind { typedef allocator<U> other; };
    allocator() {}
    template<class U> allocator(const allocator<U>&) {}
};
#pragma pack(push, 2)
template<class First, class Second> struct pair {
    typedef First first_type;
    typedef Second second_type;
    First first;
    Second second;
    pair() : first(), second() {}
    pair(const First& a, const Second& b) : first(a), second(b) {}
    template<class A, class B> pair(const pair<A, B>& p) : first(p.first), second(p.second) {}
};
#pragma pack(pop)
template<class A, class B> inline pair<A, B> make_pair(A a, B b) { return pair<A, B>(a, b); }
template<class A, class B> inline bool operator==(const pair<A, B>& a, const pair<A, B>& b) {
    return a.first == b.first && a.second == b.second;
}
template<class A, class B> inline bool operator!=(const pair<A, B>& a, const pair<A, B>& b) { return !(a == b); }
template<class A, class B> inline bool operator<(const pair<A, B>& a, const pair<A, B>& b) {
    return a.first < b.first || (!(b.first < a.first) && a.second < b.second);
}
template<class A, class B> inline bool operator>(const pair<A, B>& a, const pair<A, B>& b) { return b < a; }
template<class A, class B> inline bool operator<=(const pair<A, B>& a, const pair<A, B>& b) { return !(b < a); }
template<class A, class B> inline bool operator>=(const pair<A, B>& a, const pair<A, B>& b) { return !(a < b); }
template<class T> struct less { bool operator()(const T& a, const T& b) const { return a < b; } };
template<class T> struct greater { bool operator()(const T& a, const T& b) const { return b < a; } };
template<class T> struct equal_to { bool operator()(const T& a, const T& b) const { return a == b; } };
template<class T> struct identity { const T& operator()(const T& v) const { return v; } };
template<class P> struct select1st { const typename P::first_type& operator()(const P& v) const { return v.first; } };
struct input_iterator_tag {};
struct output_iterator_tag {};
struct forward_iterator_tag : input_iterator_tag {};
struct bidirectional_iterator_tag : forward_iterator_tag {};
struct random_access_iterator_tag : bidirectional_iterator_tag {};
template<class Category, class T, class Distance = ptrdiff_t, class Pointer = T*, class Reference = T&> struct iterator {
    typedef Category iterator_category;
    typedef T value_type;
    typedef Distance difference_type;
    typedef Pointer pointer;
    typedef Reference reference;
};
template<class I> struct iterator_traits {
    typedef typename I::iterator_category iterator_category;
    typedef typename I::value_type value_type;
    typedef typename I::difference_type difference_type;
    typedef typename I::pointer pointer;
    typedef typename I::reference reference;
};
template<class T> struct iterator_traits<T*> : iterator<random_access_iterator_tag, T> {};
template<class T> struct iterator_traits<const T*> : iterator<random_access_iterator_tag, T, ptrdiff_t, const T*, const T&> {};
namespace detail {
struct operator_less {
    template<class A, class B> bool operator()(const A& a, const B& b) const { return a < b; }
};
template<class I> inline typename iterator_traits<I>::difference_type distance(I first, I last, input_iterator_tag) {
    typename iterator_traits<I>::difference_type count = 0;
    for (; first != last; ++first) ++count;
    return count;
}
template<class I> inline typename iterator_traits<I>::difference_type distance(I first, I last, random_access_iterator_tag) {
    return last - first;
}
template<class I, class D> inline void advance(I& it, D count, input_iterator_tag) { while (count-- > 0) ++it; }
template<class I, class D> inline void advance(I& it, D count, bidirectional_iterator_tag) {
    if (count >= 0) while (count-- > 0) ++it;
    else while (count++ < 0) --it;
}
template<class I, class D> inline void advance(I& it, D count, random_access_iterator_tag) { it += count; }
}
template<class I> inline typename iterator_traits<I>::difference_type distance(I first, I last) {
    return detail::distance(first, last, typename iterator_traits<I>::iterator_category());
}
template<class I, class D> inline void advance(I& it, D count) {
    detail::advance(it, count, typename iterator_traits<I>::iterator_category());
}
template<class I> class reverse_iterator {
    I current_;
public:
    typedef I iterator_type;
    typedef typename iterator_traits<I>::iterator_category iterator_category;
    typedef typename iterator_traits<I>::value_type value_type;
    typedef typename iterator_traits<I>::difference_type difference_type;
    typedef typename iterator_traits<I>::pointer pointer;
    typedef typename iterator_traits<I>::reference reference;
    reverse_iterator() : current_() {}
    explicit reverse_iterator(I current) : current_(current) {}
    template<class J> reverse_iterator(const reverse_iterator<J>& other) : current_(other.base()) {}
    I base() const { return current_; }
    reference operator*() const { I previous = current_; return *--previous; }
    pointer operator->() const { return &operator*(); }
    reverse_iterator& operator++() { --current_; return *this; }
    reverse_iterator operator++(int) { reverse_iterator old = *this; --current_; return old; }
    reverse_iterator& operator--() { ++current_; return *this; }
    reverse_iterator operator--(int) { reverse_iterator old = *this; ++current_; return old; }
    reverse_iterator operator+(difference_type n) const { return reverse_iterator(current_ - n); }
    reverse_iterator operator-(difference_type n) const { return reverse_iterator(current_ + n); }
    reverse_iterator& operator+=(difference_type n) { current_ -= n; return *this; }
    reverse_iterator& operator-=(difference_type n) { current_ += n; return *this; }
    reference operator[](difference_type n) const { return *(*this + n); }
};
template<class I, class J> inline bool operator==(const reverse_iterator<I>& a, const reverse_iterator<J>& b) {
    return a.base() == b.base();
}
template<class I, class J> inline bool operator!=(const reverse_iterator<I>& a, const reverse_iterator<J>& b) { return !(a == b); }
template<class I, class J> inline bool operator<(const reverse_iterator<I>& a, const reverse_iterator<J>& b) { return b.base() < a.base(); }
template<class I, class J> inline bool operator>(const reverse_iterator<I>& a, const reverse_iterator<J>& b) { return b < a; }
template<class I, class J> inline bool operator<=(const reverse_iterator<I>& a, const reverse_iterator<J>& b) { return !(b < a); }
template<class I, class J> inline bool operator>=(const reverse_iterator<I>& a, const reverse_iterator<J>& b) { return !(a < b); }
template<class I, class J>
inline typename reverse_iterator<I>::difference_type operator-(const reverse_iterator<I>& a, const reverse_iterator<J>& b) {
    return b.base() - a.base();
}
template<class I> inline reverse_iterator<I> operator+(typename reverse_iterator<I>::difference_type n, const reverse_iterator<I>& it) {
    return it + n;
}
template<class C> class back_insert_iterator : public iterator<output_iterator_tag, void, void, void, void> {
    C* container_;
public:
    explicit back_insert_iterator(C& c) : container_(&c) {}
    back_insert_iterator& operator=(const typename C::value_type& value) { container_->push_back(value); return *this; }
    back_insert_iterator& operator*() { return *this; }
    back_insert_iterator& operator++() { return *this; }
    back_insert_iterator operator++(int) { return *this; }
};
template<class C> inline back_insert_iterator<C> back_inserter(C& c) { return back_insert_iterator<C>(c); }
template<class Input, class Forward> inline Forward uninitialized_copy(Input first, Input last, Forward out) {
    for (; first != last; ++first, ++out) stl::construct(&*out, *first);
    return out;
}
template<class Forward, class T> inline void uninitialized_fill(Forward first, Forward last, const T& value) {
    for (; first != last; ++first) stl::construct(&*first, value);
}
template<class Forward, class Size, class T> inline Forward uninitialized_fill_n(Forward out, Size count, const T& value) {
    while (count-- > 0) { stl::construct(&*out, value); ++out; }
    return out;
}
} // namespace stl
