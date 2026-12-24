#pragma once

#include "hashtable.h"

namespace stl {

#pragma pack(push, 2)
template<class Value, class Hash = hash<Value>, class EqualKey = equal_to<Value>, class Alloc = allocator<Value> >
class hash_set {
    typedef hashtable<Value, Value, Hash, identity<Value>, EqualKey, Alloc> table_type;
    table_type table_;

public:
    typedef Value key_type;
    typedef Value value_type;
    typedef Hash hasher;
    typedef EqualKey key_equal;
    typedef Alloc allocator_type;
    typedef typename table_type::size_type size_type;
    typedef typename table_type::difference_type difference_type;
    typedef typename table_type::const_reference reference;
    typedef typename table_type::const_reference const_reference;
    typedef typename table_type::const_pointer pointer;
    typedef typename table_type::const_pointer const_pointer;
    typedef typename table_type::const_iterator iterator;
    typedef typename table_type::const_iterator const_iterator;

    hash_set() {}
    explicit hash_set(size_type buckets, const Hash& hash = Hash(), const EqualKey& equal = EqualKey(), const Alloc& alloc = Alloc())
        : table_(buckets, hash, equal, identity<Value>(), alloc) {}
    template<class InputIterator>
    hash_set(InputIterator first, InputIterator last, size_type buckets = hashtable_default_bucket_hint, const Hash& hash = Hash(),
         const EqualKey& equal = EqualKey(), const Alloc& alloc = Alloc())
        : table_(buckets, hash, equal, identity<Value>(), alloc) { table_.insert_unique(first, last); }

    allocator_type get_allocator() const { return table_.get_allocator(); }
    hasher hash_funct() const { return table_.hash_funct(); }
    key_equal key_eq() const { return table_.key_eq(); }
    iterator begin() { return table_.begin(); }
    const_iterator begin() const { return table_.begin(); }
    iterator end() { return table_.end(); }
    const_iterator end() const { return table_.end(); }
    bool empty() const { return table_.empty(); }
    size_type size() const { return table_.size(); }
    size_type max_size() const { return table_.max_size(); }
    size_type bucket_count() const { return table_.bucket_count(); }
    size_type max_bucket_count() const { return table_.max_bucket_count(); }
    size_type elems_in_bucket(size_type bucket) const { return table_.elems_in_bucket(bucket); }
    void resize(size_type count) { table_.resize(count); }

    pair<iterator, bool> insert(const value_type& value) { return table_.insert_unique(value); }
    pair<iterator, bool> insert_noresize(const value_type& value) { return table_.insert_unique_noresize(value); }
    template<class InputIterator>
    void insert(InputIterator first, InputIterator last) { table_.insert_unique(first, last); }
    void erase(iterator position) { table_.erase(typename table_type::iterator(position.node_, position.table_)); }
    void erase(iterator first, iterator last) {
        table_.erase(typename table_type::iterator(first.node_, first.table_), typename table_type::iterator(last.node_, last.table_));
    }
    size_type erase(const Value& key) { return table_.erase(key); }
    void clear() { table_.clear(); }
    void swap(hash_set& other) { table_.swap(other.table_); }
    iterator find(const Value& key) { return table_.find(key); }
    const_iterator find(const Value& key) const { return table_.find(key); }
    size_type count(const Value& key) const { return table_.count(key); }
    pair<iterator, iterator> equal_range(const Value& key) { return table_.equal_range(key); }
    pair<const_iterator, const_iterator> equal_range(const Value& key) const { return table_.equal_range(key); }

};

template<class V, class H, class E, class A>
inline bool operator==(const hash_set<V, H, E, A>& left, const hash_set<V, H, E, A>& right) {
    if (left.size() != right.size())
        return false;
    typename hash_set<V, H, E, A>::const_iterator first = left.begin();
    typename hash_set<V, H, E, A>::const_iterator last = right.begin();
    for (; first != left.end(); ++first, ++last)
        if (!(*first == *last))
            return false;
    return true;
}
template<class V, class H, class E, class A>
inline bool operator!=(const hash_set<V, H, E, A>& left, const hash_set<V, H, E, A>& right) { return !(left == right); }
template<class V, class H, class E, class A>
inline void swap(hash_set<V, H, E, A>& left, hash_set<V, H, E, A>& right) { left.swap(right); }
#pragma pack(pop)

}
