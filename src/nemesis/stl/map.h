#pragma once

#include "tree.h"
#include "algorithm.h"

namespace stl {

#pragma pack(push, 2)
template<class Key, class T, class Compare = less<Key>, class Alloc = allocator<pair<const Key, T> > >
class map {
    typedef tree<Key, pair<const Key, T>, select1st<pair<const Key, T> >, Compare, Alloc> tree_type;
    tree_type tree_;

public:
    typedef Key key_type;
    typedef T mapped_type;
    typedef pair<const Key, T> value_type;
    typedef Compare key_compare;
    typedef Alloc allocator_type;
    typedef typename tree_type::size_type size_type;
    typedef typename tree_type::difference_type difference_type;
    typedef typename tree_type::reference reference;
    typedef typename tree_type::const_reference const_reference;
    typedef typename tree_type::pointer pointer;
    typedef typename tree_type::const_pointer const_pointer;
    typedef typename tree_type::iterator iterator;
    typedef typename tree_type::const_iterator const_iterator;
    typedef typename tree_type::reverse_iterator reverse_iterator;
    typedef typename tree_type::const_reverse_iterator const_reverse_iterator;

    class value_compare {
        Compare compare_;
    public:
        explicit value_compare(Compare compare) : compare_(compare) {}
        bool operator()(const value_type& left, const value_type& right) const { return compare_(left.first, right.first); }
    };

    map() {}
    explicit map(const Compare& compare, const Alloc& alloc = Alloc()) : tree_(compare, alloc) {}
    template<class InputIterator>
    map(InputIterator first, InputIterator last, const Compare& compare = Compare(), const Alloc& alloc = Alloc())
        : tree_(compare, alloc) { tree_.insert_unique(first, last); }

    allocator_type get_allocator() const { return tree_.get_allocator(); }
    key_compare key_comp() const { return tree_.key_comp(); }
    value_compare value_comp() const { return value_compare(key_comp()); }
    iterator begin() { return tree_.begin(); }
    const_iterator begin() const { return tree_.begin(); }
    iterator end() { return tree_.end(); }
    const_iterator end() const { return tree_.end(); }
    reverse_iterator rbegin() { return tree_.rbegin(); }
    const_reverse_iterator rbegin() const { return tree_.rbegin(); }
    reverse_iterator rend() { return tree_.rend(); }
    const_reverse_iterator rend() const { return tree_.rend(); }
    bool empty() const { return tree_.empty(); }
    size_type size() const { return tree_.size(); }
    size_type max_size() const { return tree_.max_size(); }

    pair<iterator, bool> insert(const value_type& value) { return tree_.insert_unique(value); }
    iterator insert(iterator hint, const value_type& value) { return tree_.insert_unique(hint, value); }
    template<class InputIterator>
    void insert(InputIterator first, InputIterator last) { tree_.insert_unique(first, last); }
    void erase(iterator position) { tree_.erase(position); }
    void erase(iterator first, iterator last) { tree_.erase(first, last); }
    size_type erase(const Key& key) { return tree_.erase(key); }
    void clear() { tree_.clear(); }
    void swap(map& other) { tree_.swap(other.tree_); }
    iterator find(const Key& key) { return tree_.find(key); }
    const_iterator find(const Key& key) const { return tree_.find(key); }
    size_type count(const Key& key) const { return tree_.count(key); }
    iterator lower_bound(const Key& key) { return tree_.lower_bound(key); }
    const_iterator lower_bound(const Key& key) const { return tree_.lower_bound(key); }
    iterator upper_bound(const Key& key) { return tree_.upper_bound(key); }
    const_iterator upper_bound(const Key& key) const { return tree_.upper_bound(key); }
    pair<iterator, iterator> equal_range(const Key& key) { return tree_.equal_range(key); }
    pair<const_iterator, const_iterator> equal_range(const Key& key) const { return tree_.equal_range(key); }

    T& operator[](const Key& key) {
        iterator position = lower_bound(key);
        if (position == end() || key_comp()(key, position->first))
            position = insert(position, value_type(key, T()));
        return position->second;
    }
};

template<class K, class T, class C, class A>
inline bool operator==(const map<K, T, C, A>& left, const map<K, T, C, A>& right) {
    return left.size() == right.size() && stl::equal(left.begin(), left.end(), right.begin());
}
template<class K, class T, class C, class A>
inline bool operator!=(const map<K, T, C, A>& left, const map<K, T, C, A>& right) { return !(left == right); }
template<class K, class T, class C, class A>
inline bool operator<(const map<K, T, C, A>& left, const map<K, T, C, A>& right) {
    return stl::lexicographical_compare(left.begin(), left.end(), right.begin(), right.end());
}
template<class K, class T, class C, class A>
inline bool operator>(const map<K, T, C, A>& left, const map<K, T, C, A>& right) { return right < left; }
template<class K, class T, class C, class A>
inline bool operator<=(const map<K, T, C, A>& left, const map<K, T, C, A>& right) { return !(right < left); }
template<class K, class T, class C, class A>
inline bool operator>=(const map<K, T, C, A>& left, const map<K, T, C, A>& right) { return !(left < right); }
template<class K, class T, class C, class A>
inline void swap(map<K, T, C, A>& left, map<K, T, C, A>& right) { left.swap(right); }

template<class Key, class T, class Compare = less<Key>, class Alloc = allocator<pair<const Key, T> > >
class multimap {
    typedef tree<Key, pair<const Key, T>, select1st<pair<const Key, T> >, Compare, Alloc> tree_type;
    tree_type tree_;

public:
    typedef Key key_type;
    typedef T mapped_type;
    typedef pair<const Key, T> value_type;
    typedef Compare key_compare;
    typedef Alloc allocator_type;
    typedef typename tree_type::size_type size_type;
    typedef typename tree_type::difference_type difference_type;
    typedef typename tree_type::reference reference;
    typedef typename tree_type::const_reference const_reference;
    typedef typename tree_type::pointer pointer;
    typedef typename tree_type::const_pointer const_pointer;
    typedef typename tree_type::iterator iterator;
    typedef typename tree_type::const_iterator const_iterator;
    typedef typename tree_type::reverse_iterator reverse_iterator;
    typedef typename tree_type::const_reverse_iterator const_reverse_iterator;

    class value_compare {
        Compare compare_;
    public:
        explicit value_compare(Compare compare) : compare_(compare) {}
        bool operator()(const value_type& left, const value_type& right) const { return compare_(left.first, right.first); }
    };

    multimap() {}
    explicit multimap(const Compare& compare, const Alloc& alloc = Alloc()) : tree_(compare, alloc) {}
    template<class InputIterator>
    multimap(InputIterator first, InputIterator last, const Compare& compare = Compare(), const Alloc& alloc = Alloc())
        : tree_(compare, alloc) { tree_.insert_equal(first, last); }

    allocator_type get_allocator() const { return tree_.get_allocator(); }
    key_compare key_comp() const { return tree_.key_comp(); }
    value_compare value_comp() const { return value_compare(key_comp()); }
    iterator begin() { return tree_.begin(); }
    const_iterator begin() const { return tree_.begin(); }
    iterator end() { return tree_.end(); }
    const_iterator end() const { return tree_.end(); }
    reverse_iterator rbegin() { return tree_.rbegin(); }
    const_reverse_iterator rbegin() const { return tree_.rbegin(); }
    reverse_iterator rend() { return tree_.rend(); }
    const_reverse_iterator rend() const { return tree_.rend(); }
    bool empty() const { return tree_.empty(); }
    size_type size() const { return tree_.size(); }
    size_type max_size() const { return tree_.max_size(); }

    iterator insert(const value_type& value) { return tree_.insert_equal(value); }
    iterator insert(iterator hint, const value_type& value) { return tree_.insert_equal(hint, value); }
    template<class InputIterator>
    void insert(InputIterator first, InputIterator last) { tree_.insert_equal(first, last); }
    void erase(iterator position) { tree_.erase(position); }
    void erase(iterator first, iterator last) { tree_.erase(first, last); }
    size_type erase(const Key& key) { return tree_.erase(key); }
    void clear() { tree_.clear(); }
    void swap(multimap& other) { tree_.swap(other.tree_); }
    iterator find(const Key& key) { return tree_.find(key); }
    const_iterator find(const Key& key) const { return tree_.find(key); }
    size_type count(const Key& key) const { return tree_.count(key); }
    iterator lower_bound(const Key& key) { return tree_.lower_bound(key); }
    const_iterator lower_bound(const Key& key) const { return tree_.lower_bound(key); }
    iterator upper_bound(const Key& key) { return tree_.upper_bound(key); }
    const_iterator upper_bound(const Key& key) const { return tree_.upper_bound(key); }
    pair<iterator, iterator> equal_range(const Key& key) { return tree_.equal_range(key); }
    pair<const_iterator, const_iterator> equal_range(const Key& key) const { return tree_.equal_range(key); }
};

template<class K, class T, class C, class A>
inline bool operator==(const multimap<K, T, C, A>& left, const multimap<K, T, C, A>& right) {
    return left.size() == right.size() && stl::equal(left.begin(), left.end(), right.begin());
}
template<class K, class T, class C, class A>
inline bool operator!=(const multimap<K, T, C, A>& left, const multimap<K, T, C, A>& right) { return !(left == right); }
template<class K, class T, class C, class A>
inline bool operator<(const multimap<K, T, C, A>& left, const multimap<K, T, C, A>& right) {
    return stl::lexicographical_compare(left.begin(), left.end(), right.begin(), right.end());
}
template<class K, class T, class C, class A>
inline bool operator>(const multimap<K, T, C, A>& left, const multimap<K, T, C, A>& right) { return right < left; }
template<class K, class T, class C, class A>
inline bool operator<=(const multimap<K, T, C, A>& left, const multimap<K, T, C, A>& right) { return !(right < left); }
template<class K, class T, class C, class A>
inline bool operator>=(const multimap<K, T, C, A>& left, const multimap<K, T, C, A>& right) { return !(left < right); }
template<class K, class T, class C, class A>
inline void swap(multimap<K, T, C, A>& left, multimap<K, T, C, A>& right) { left.swap(right); }

#pragma pack(pop)

} // namespace stl
