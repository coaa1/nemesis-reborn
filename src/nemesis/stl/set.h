#pragma once

#include "tree.h"
#include "algorithm.h"

namespace stl {

#pragma pack(push, 2)
template<class Key, class Compare = less<Key>, class Alloc = allocator<Key> >
class set {
    typedef tree<Key, Key, identity<Key>, Compare, Alloc> tree_type;
    tree_type tree_;

public:
    typedef Key key_type;
    typedef Key value_type;
    typedef Compare key_compare;
    typedef Compare value_compare;
    typedef Alloc allocator_type;
    typedef typename tree_type::size_type size_type;
    typedef typename tree_type::difference_type difference_type;
    typedef const Key& reference;
    typedef const Key& const_reference;
    typedef const Key* pointer;
    typedef const Key* const_pointer;
    typedef typename tree_type::const_iterator iterator;
    typedef typename tree_type::const_iterator const_iterator;
    typedef typename tree_type::const_reverse_iterator reverse_iterator;
    typedef typename tree_type::const_reverse_iterator const_reverse_iterator;

    set() {}
    explicit set(const Compare& compare, const Alloc& alloc = Alloc()) : tree_(compare, alloc) {}
    template<class InputIterator>
    set(InputIterator first, InputIterator last, const Compare& compare = Compare(), const Alloc& alloc = Alloc())
        : tree_(compare, alloc) { tree_.insert_unique(first, last); }

    allocator_type get_allocator() const { return tree_.get_allocator(); }
    key_compare key_comp() const { return tree_.key_comp(); }
    value_compare value_comp() const { return tree_.key_comp(); }
    iterator begin() const { return tree_.begin(); }
    iterator end() const { return tree_.end(); }
    reverse_iterator rbegin() const { return tree_.rbegin(); }
    reverse_iterator rend() const { return tree_.rend(); }
    bool empty() const { return tree_.empty(); }
    size_type size() const { return tree_.size(); }
    size_type max_size() const { return tree_.max_size(); }

    pair<iterator, bool> insert(const value_type& value) {
        pair<typename tree_type::iterator, bool> result = tree_.insert_unique(value);
        return pair<iterator, bool>(result.first, result.second);
    }
    iterator insert(iterator hint, const value_type& value) {
        return tree_.insert_unique(typename tree_type::iterator(hint.node_), value);
    }
    template<class InputIterator>
    void insert(InputIterator first, InputIterator last) { tree_.insert_unique(first, last); }
    void erase(iterator position) { tree_.erase(typename tree_type::iterator(position.node_)); }
    void erase(iterator first, iterator last) {
        tree_.erase(typename tree_type::iterator(first.node_), typename tree_type::iterator(last.node_));
    }
    size_type erase(const Key& key) { return tree_.erase(key); }
    void clear() { tree_.clear(); }
    void swap(set& other) { tree_.swap(other.tree_); }
    iterator find(const Key& key) const { return tree_.find(key); }
    template<class SearchKey, class Order = Compare, class = typename Order::is_transparent>
    iterator find(const SearchKey& key) const { return tree_.find(key); }
    size_type count(const Key& key) const { return tree_.count(key); }
    iterator lower_bound(const Key& key) const { return tree_.lower_bound(key); }
    iterator upper_bound(const Key& key) const { return tree_.upper_bound(key); }
    pair<iterator, iterator> equal_range(const Key& key) const { return tree_.equal_range(key); }
};

template<class K, class C, class A>
inline bool operator==(const set<K, C, A>& left, const set<K, C, A>& right) {
    return left.size() == right.size() && stl::equal(left.begin(), left.end(), right.begin());
}
template<class K, class C, class A>
inline bool operator!=(const set<K, C, A>& left, const set<K, C, A>& right) { return !(left == right); }
template<class K, class C, class A>
inline bool operator<(const set<K, C, A>& left, const set<K, C, A>& right) {
    return stl::lexicographical_compare(left.begin(), left.end(), right.begin(), right.end());
}
template<class K, class C, class A>
inline bool operator>(const set<K, C, A>& left, const set<K, C, A>& right) { return right < left; }
template<class K, class C, class A>
inline bool operator<=(const set<K, C, A>& left, const set<K, C, A>& right) { return !(right < left); }
template<class K, class C, class A>
inline bool operator>=(const set<K, C, A>& left, const set<K, C, A>& right) { return !(left < right); }
template<class K, class C, class A>
inline void swap(set<K, C, A>& left, set<K, C, A>& right) { left.swap(right); }

template<class Key, class Compare = less<Key>, class Alloc = allocator<Key> >
class multiset {
    typedef tree<Key, Key, identity<Key>, Compare, Alloc> tree_type;
    tree_type tree_;

public:
    typedef Key key_type;
    typedef Key value_type;
    typedef Compare key_compare;
    typedef Compare value_compare;
    typedef Alloc allocator_type;
    typedef typename tree_type::size_type size_type;
    typedef typename tree_type::difference_type difference_type;
    typedef const Key& reference;
    typedef const Key& const_reference;
    typedef const Key* pointer;
    typedef const Key* const_pointer;
    typedef typename tree_type::const_iterator iterator;
    typedef typename tree_type::const_iterator const_iterator;
    typedef typename tree_type::const_reverse_iterator reverse_iterator;
    typedef typename tree_type::const_reverse_iterator const_reverse_iterator;

    multiset() {}
    explicit multiset(const Compare& compare, const Alloc& alloc = Alloc()) : tree_(compare, alloc) {}
    template<class InputIterator>
    multiset(InputIterator first, InputIterator last, const Compare& compare = Compare(), const Alloc& alloc = Alloc())
        : tree_(compare, alloc) { tree_.insert_equal(first, last); }

    allocator_type get_allocator() const { return tree_.get_allocator(); }
    key_compare key_comp() const { return tree_.key_comp(); }
    value_compare value_comp() const { return tree_.key_comp(); }
    iterator begin() const { return tree_.begin(); }
    iterator end() const { return tree_.end(); }
    reverse_iterator rbegin() const { return tree_.rbegin(); }
    reverse_iterator rend() const { return tree_.rend(); }
    bool empty() const { return tree_.empty(); }
    size_type size() const { return tree_.size(); }
    size_type max_size() const { return tree_.max_size(); }

    iterator insert(const value_type& value) { return tree_.insert_equal(value); }
    iterator insert(iterator hint, const value_type& value) {
        return tree_.insert_equal(typename tree_type::iterator(hint.node_), value);
    }
    template<class InputIterator>
    void insert(InputIterator first, InputIterator last) { tree_.insert_equal(first, last); }
    void erase(iterator position) { tree_.erase(typename tree_type::iterator(position.node_)); }
    void erase(iterator first, iterator last) {
        tree_.erase(typename tree_type::iterator(first.node_), typename tree_type::iterator(last.node_));
    }
    size_type erase(const Key& key) { return tree_.erase(key); }
    void clear() { tree_.clear(); }
    void swap(multiset& other) { tree_.swap(other.tree_); }
    iterator find(const Key& key) const { return tree_.find(key); }
    size_type count(const Key& key) const { return tree_.count(key); }
    iterator lower_bound(const Key& key) const { return tree_.lower_bound(key); }
    iterator upper_bound(const Key& key) const { return tree_.upper_bound(key); }
    pair<iterator, iterator> equal_range(const Key& key) const { return tree_.equal_range(key); }
};

template<class K, class C, class A>
inline bool operator==(const multiset<K, C, A>& left, const multiset<K, C, A>& right) {
    return left.size() == right.size() && stl::equal(left.begin(), left.end(), right.begin());
}
template<class K, class C, class A>
inline bool operator!=(const multiset<K, C, A>& left, const multiset<K, C, A>& right) { return !(left == right); }
template<class K, class C, class A>
inline bool operator<(const multiset<K, C, A>& left, const multiset<K, C, A>& right) {
    return stl::lexicographical_compare(left.begin(), left.end(), right.begin(), right.end());
}
template<class K, class C, class A>
inline bool operator>(const multiset<K, C, A>& left, const multiset<K, C, A>& right) { return right < left; }
template<class K, class C, class A>
inline bool operator<=(const multiset<K, C, A>& left, const multiset<K, C, A>& right) { return !(right < left); }
template<class K, class C, class A>
inline bool operator>=(const multiset<K, C, A>& left, const multiset<K, C, A>& right) { return !(left < right); }
template<class K, class C, class A>
inline void swap(multiset<K, C, A>& left, multiset<K, C, A>& right) { left.swap(right); }

#pragma pack(pop)

} // namespace stl
