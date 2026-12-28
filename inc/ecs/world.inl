#pragma once

#include "world.h"

#include <vector>
#include <memory>
#include <queue>
#include <cassert>
#include <cmath>

#include "entity.h"
#include "registry.h"
#include "details/archetype_storage.h"

namespace ecs
{
	inline decltype(world::_worlds) world::_worlds;
	inline decltype(world::_world_index_queue) world::_world_index_queue;

	inline world::world(world_index_type index)
		: _world_index(index)
	{
	}

	template <typename>
	inline world::world()
	{
		if (_world_index_queue.empty())
		{
			_world_index = world_index_type(_worlds.size());
			assert(_world_index < npos);
			_worlds.emplace_back(this);
		}
		else
		{
			auto index = _world_index = _world_index_queue.front();
			_world_index_queue.pop();
			_worlds[index] = this;
		}
	}

	template <typename>
	inline world::world(world&& move)
		: _world_index(npos)
	{
		swap(move);
	}

	template <typename>
	inline world& world::operator=(world&& move)
	{
		swap(move);
		return *this;
	}

	template <typename>
	inline void world::swap(world& other)
	{
		_archetypes.swap(other._archetypes);
		std::swap(_entity_max, other._entity_max);
		std::swap(_world_index, other._world_index);
		std::swap(_entity_mapping, other._entity_mapping);
		std::swap(_entity_mapping_queue, other._entity_mapping_queue);

		if (_world_index != npos)
			_worlds[_world_index] = this;

		if (other._world_index != npos)
			_worlds[other._world_index] = &other;
	}

	template<bool _Inheritable>
	static typename world::world_storage_internal_t<_Inheritable>::create_t world::create_world_internal(world_vector_t<typename world_storage_internal_t<_Inheritable>::store_t>& worlds)
	{
		return world();
	}

	template <>
	inline world::world_storage_internal_t<false>::create_t world::create_world_internal<false>(world_vector_t<world_storage_internal_t<false>::store_t>& worlds)
	{
		if (_world_index_queue.empty())
		{
			auto index = world_index_type(worlds.size());
			assert(index < npos);

			return worlds.emplace_back(index);
		}
		else
		{
			auto index = _world_index_queue.front();
			_world_index_queue.pop();

			auto& w = worlds[index];
			w.~world();
			new (&w) world(index);

			return w;
		}
	}

	inline world::world_storage_type::create_t world::create_world()
	{
		return create_world_internal<ecs::config::world_inheritable>(_worlds);
	}

	inline world::~world()
	{
		if (_world_index != npos)
			_world_index_queue.push(_world_index);
	}
	
	template<typename... _Components>
	inline details::archetype_storage<_Components...>& world::emplace_archetype()
	{
		constexpr auto bitmask = config::registry::template bit_mask_of<_Components...>;
		for (auto& archetype : _archetypes)
		{
			if (archetype.component_mask() == bitmask)
				return reinterpret_cast<details::archetype_storage<_Components...>&>(archetype);
		}

		auto& archetype = _archetypes.emplace_back();
		archetype.initialize<_Components...>();

		return reinterpret_cast<details::archetype_storage<_Components...>&>(archetype);
	}

	inline details::archetype_storage<>& world::runtime_emplace_archetype(size_t bitmask)
	{
		for (auto& archetype : _archetypes)
		{
			if (archetype.component_mask() == bitmask)
				return static_cast<details::archetype_storage<>&>(archetype);
		}

		auto& archetype = _archetypes.emplace_back();
		archetype.runtime_initialize(bitmask, config::registry::components());

		return archetype;
	}

	inline std::pair<entity, details::entity_target&> world::allocate_entity()
	{
		uint32_t entity_id;
		if (_entity_mapping_queue.empty())
		{
			entity_id = _entity_max++;

			if (entity_id >= _entity_mapping.size())
				_entity_mapping.resize(entity_id + 1ull);
		}
		else
		{
			entity_id = _entity_mapping_queue.front();
			_entity_mapping_queue.pop();
		}

		auto& mapping = _entity_mapping[entity_id];
		auto entity_version = mapping._version;

		return { entity(entity_id, entity_version, _world_index), mapping };
	}

	template<typename... _Components>
	inline entity world::emplace_entity()
	{
		auto [entity, mapping] = allocate_entity();

		auto& storage = emplace_archetype<_Components...>();
		auto storage_index = storage.emplace(entity);

		mapping.set(reinterpret_cast<details::archetype_storage<>*>(&storage), storage_index);

		return entity;
	}

	template<typename... _Components, typename>
	inline entity world::emplace_entity(_Components&&... move)
	{
		auto [entity, mapping] = allocate_entity();

		auto& storage = emplace_archetype<_Components...>();
		auto storage_index = storage.emplace(entity, std::forward<_Components>(move)...);

		mapping.set(reinterpret_cast<details::archetype_storage<>*>(&storage), storage_index);

		return entity;
	}

	inline bool world::erase_entity(entity entity)
	{
		details::entity_target entity_reference;
		if (get_entity(entity, entity_reference))
		{
			_entity_mapping_queue.push(entity.get_id());
			_entity_mapping[entity.get_id()].invalidate();

			auto replaced = entity_reference._archetype->erase(entity_reference._index);
			if (replaced != entity::npos)
				_entity_mapping[replaced].move(entity_reference._index);

			return true;
		}

		return false;
	}

	/*template<typename... _Components>
	inline void world::reserve_entities(size_t size)
	{
		auto& storage = (details::archetype_storage<bucketSize, _Components...>&)emplace_archetype<_Components...>();
		storage.reserve(size);
	}*/

	template<typename _Component, typename... _Args, typename>
	inline bool world::add_entity_component(entity entity, _Args&&... args)
	{
		details::entity_target entity_reference;
		if (get_entity(entity, entity_reference))
		{
			auto mask = entity_reference._archetype->component_mask();
			auto new_mask = mask | ecs::config::registry::template bit_mask_of<_Component>;

			if (new_mask != mask)
			{
				auto& archetype = runtime_emplace_archetype(new_mask);
				auto [ newIndex, bucket, replaced ] = entity_reference._archetype->runtime_move(entity_reference._index, archetype,	config::registry::components());

				size_t component_offset = archetype.component_offset(ecs::config::registry::template index_of<_Component>);
				auto& component = bucket->get_unsafe<_Component>(component_offset, newIndex % config::bucket_size);
				new (&component) _Component(std::forward<_Args>(args)...);

				_entity_mapping[entity.get_id()].move(newIndex, archetype);

				if (replaced != entity::npos)
					_entity_mapping[replaced].move(entity_reference._index);

				return true;
			}
		}

		return false;
	}
		
	template<typename _Component, typename>
	inline bool world::remove_entity_component(entity entity)
	{
		details::entity_target entity_reference;
		if (get_entity(entity, entity_reference))
		{
			auto mask = entity_reference._archetype->component_mask();
			auto new_mask = mask & ~ecs::config::registry::template bit_mask_of<_Component>;

			if (new_mask != mask)
			{
				auto& archetype = runtime_emplace_archetype(new_mask);
				auto [newIndex, bucket, replaced] = entity_reference._archetype->runtime_move(entity_reference._index, archetype, config::registry::components());

				// added again it is enabled, like any other
				size_t element = newIndex % config::bucket_size;
				bucket->set_disabled(element, bucket->get_disabled(element) & new_mask);

				_entity_mapping[entity.get_id()].move(newIndex, archetype);

				if (replaced != entity::npos)
					_entity_mapping[replaced].move(entity_reference._index);

				return true;
			}
		}

		return false;
	}

	template<typename _T>
	inline decay_wrapper_t<_T>* world::get_entity_component(entity entity)
	{
		details::entity_target entity_reference;
		if constexpr (is_enabled_v<_T>)
		{
			using Component = decay_enabled_t<_T>;
			if (get_entity(entity, entity_reference))
			{
				constexpr size_t bit = config::registry::template bit_mask_of<Component>;
				size_t index = entity_reference._index % config::bucket_size;
				size_t bucketIndex = entity_reference._index / config::bucket_size;
				auto& bucket = entity_reference._archetype->get_buckets()[bucketIndex];

				if (bucket->get_disabled(index) & bit)
					return nullptr;

				return entity_reference._archetype->get_component<Component>(entity_reference);
			}
			return nullptr;
		}
		else if constexpr (is_disabled_v<_T>)
		{
			using Component = decay_disabled_t<_T>;
			if (get_entity(entity, entity_reference))
			{
				constexpr size_t bit = config::registry::template bit_mask_of<Component>;
				size_t index = entity_reference._index % config::bucket_size;
				size_t bucketIndex = entity_reference._index / config::bucket_size;
				auto& bucket = entity_reference._archetype->get_buckets()[bucketIndex];

				if (!(bucket->get_disabled(index) & bit))
					return nullptr;

				return entity_reference._archetype->get_component<Component>(entity_reference);
			}
			return nullptr;
		}
		else
		{
			return get_entity(entity, entity_reference)
				? entity_reference._archetype->get_component<_T>(entity_reference)
				: nullptr;
		}
	}

	template<typename _T>
	inline decay_wrapper_t<_T>* world::get_entity_component_any_world(entity entity)
	{
		return entity.get_world() < _worlds.size()
			? _worlds[entity.get_world()]->get_entity_component<_T>(entity)
			: nullptr;
	}

	template<typename _Component, typename>
	inline bool world::disable_component(entity entity)
	{
		details::entity_target entity_reference;
		if (get_entity(entity, entity_reference))
		{
			constexpr size_t bit = config::registry::template bit_mask_of<_Component>;
			if (!(entity_reference._archetype->component_mask() & bit))
				return false;

			size_t index = entity_reference._index % config::bucket_size;
			size_t bucketIndex = entity_reference._index / config::bucket_size;
			auto& bucket = entity_reference._archetype->get_buckets()[bucketIndex];
			bucket->set_disabled(index, bucket->get_disabled(index) | bit);
			return true;
		}
		return false;
	}

	template<typename _Component, typename>
	inline bool world::enable_component(entity entity)
	{
		details::entity_target entity_reference;
		if (get_entity(entity, entity_reference))
		{
			constexpr size_t bit = config::registry::template bit_mask_of<_Component>;
			if (!(entity_reference._archetype->component_mask() & bit))
				return false;

			size_t index = entity_reference._index % config::bucket_size;
			size_t bucketIndex = entity_reference._index / config::bucket_size;
			auto& bucket = entity_reference._archetype->get_buckets()[bucketIndex];
			bucket->set_disabled(index, bucket->get_disabled(index) & ~bit);
			return true;
		}
		return false;
	}

	template<typename _Component, typename>
	inline bool world::is_component_enabled(entity entity)
	{
		details::entity_target entity_reference;
		if (get_entity(entity, entity_reference))
		{
			constexpr size_t bit = config::registry::template bit_mask_of<_Component>;
			if (!(entity_reference._archetype->component_mask() & bit))
				return false;

			size_t index = entity_reference._index % config::bucket_size;
			size_t bucketIndex = entity_reference._index / config::bucket_size;
			auto& bucket = entity_reference._archetype->get_buckets()[bucketIndex];
			return !(bucket->get_disabled(index) & bit);
		}
		return false;
	}
	
	inline bool world::get_entity(entity entity, details::entity_target& target)
	{
		if (entity.get_id() < _entity_mapping.size())
		{
			target = _entity_mapping[entity.get_id()];
			return entity == ecs::entity(entity.get_id(), target._version, _world_index);
		}

		return false;
	}

	template<typename _Arg>
	inline __forceinline constexpr decltype(auto) world::forward_argument(size_t i, const details::archetype_storage<>::bucket& bucket, uintptr_t offset)
	{
		uintptr_t matrix = reinterpret_cast<uintptr_t>(&bucket.components());
		return reinterpret_cast<_Arg*>(matrix + offset)[i];
	}

	template<>
	__forceinline constexpr decltype(auto) world::forward_argument<entity>(size_t i, const details::archetype_storage<>::bucket& bucket, uintptr_t offset)
	{
		return (bucket.get_entity(i));
	}

	template<size_t _EnabledMask, size_t _DisabledMask, typename _Func, typename... _Args>
	inline __forceinline constexpr void world::apply_to_bucket_entities(const details::query_func<_Func, _Args...>& func, size_t count, const details::archetype_storage<>::bucket& bucket, const std::array<uintptr_t, sizeof...(_Args)>& position)
	{
		typedef registry<_Args...> indexer;

		for (size_t i = 0; i < count; ++i)
		{
			if constexpr (_EnabledMask != 0 || _DisabledMask != 0)
			{
				size_t disabled = bucket.get_disabled(i);
				if ((disabled & _EnabledMask) || (~disabled & _DisabledMask))
					continue;
			}

#pragma warning( suppress : 28020 ) // MSVC code analyzer shows false positives on std::array[p < n]
			func(forward_argument<_Args>(i, bucket, position[indexer::template index_of<_Args>])...);
		}
	}

	template<size_t _EnabledMask, size_t _DisabledMask, typename _Func, typename... _Args>
	inline __forceinline constexpr void world::apply_to_archetype_entities(const details::query_func<_Func, _Args...>& func, details::archetype_storage<>& archetype)
	{
		const std::array<uintptr_t, sizeof...(_Args)> position{(archetype.component_offset<config::registry::template index_of<_Args>>())...};
		const size_t lastbucketSize = archetype.size() % config::bucket_size;

		auto* bucket = archetype.get_buckets().data();
		const auto* endbucket = bucket + (archetype.size() / config::bucket_size);

		for (; bucket < endbucket; ++bucket)
			apply_to_bucket_entities<_EnabledMask, _DisabledMask>(func, config::bucket_size, **bucket, position);

		// apply to the remaining in our last bucket
		if (lastbucketSize > 0)
			apply_to_bucket_entities<_EnabledMask, _DisabledMask>(func, lastbucketSize, **bucket, position);
	}

	template<size_t _EnabledMask, size_t _DisabledMask, typename _Func, typename... _Args>
	inline constexpr void world::apply_to_archetype_entities_mutable(const details::query_func<_Func, _Args...>& func, details::archetype_storage<>& archetype)
	{
		typedef registry<_Args...> indexer;

		if (archetype.size() == 0)
			return;

		const std::array<uintptr_t, sizeof...(_Args)> position{ (archetype.component_offset<config::registry::template index_of<_Args>>())... };

		auto* bucket = archetype.get_buckets().data();

		for (size_t count = 0, i = 0; ; )
		{
			if constexpr (_EnabledMask != 0 || _DisabledMask != 0)
			{
				size_t disabled = (*bucket)->get_disabled(i);
				if ((disabled & _EnabledMask) || (~disabled & _DisabledMask))
				{
					if (++count >= archetype.size())
						return;

					if (++i >= config::bucket_size)
					{
						i = 0;
						++bucket;
					}
					continue;
				}
			}

			const entity& ent = (*bucket)->get_entity(i);
			auto prevId = ent.get_id();

#pragma warning( suppress : 28020 ) // MSVC code analyzer shows false positives on std::array[p < n]
			func(forward_argument<_Args>(i, **bucket, position[indexer::template index_of<_Args>])...);

			if (count >= archetype.size())
				return;
			else if (prevId == ent.get_id())
			{
				if (++count >= archetype.size())
					return;

				if (++i >= config::bucket_size)
				{
					i = 0;
					++bucket;
				}
			}
		}
	}

	template<typename _Func, typename... _Args, typename... _Extra>
	inline void world::apply_to_qualifying_entities(const details::query_func<_Func, _Args...>& func, ecs::pack<_Extra...>)
	{
		constexpr size_t enabledMask = config::registry::template enabled_check_mask<_Args..., _Extra...>;
		constexpr size_t disabledMask = config::registry::template disabled_check_mask<_Args..., _Extra...>;

		// cache it, preventing .end() rereads on each iteration
		auto archetype = _archetypes.begin(), endArchetype = _archetypes.end();
		for (; archetype != endArchetype; ++archetype)
		{
			if (config::registry::template qualifies<_Args...>(archetype->component_mask(), ecs::pack<_Extra...>()))
				apply_to_archetype_entities<enabledMask, disabledMask>(func, *archetype);
		}
	}

	template<typename _Func, typename... _Args, typename... _Extra>
	inline void world::apply_to_qualifying_entities_mutable(const details::query_func<_Func, _Args...>& func, ecs::pack<_Extra...>)
	{
		constexpr size_t enabledMask = config::registry::template enabled_check_mask<_Args..., _Extra...>;
		constexpr size_t disabledMask = config::registry::template disabled_check_mask<_Args..., _Extra...>;

		// TODO: ignore any moved entities to archetypes later in the chain

		// cache it, preventing .end() rereads on each iteration
		auto archetype = _archetypes.begin(), endArchetype = _archetypes.end();
		for (; archetype != endArchetype; ++archetype)
		{
			if (config::registry::template qualifies<_Args...>(archetype->component_mask(), ecs::pack<_Extra...>()))
				apply_to_archetype_entities_mutable<enabledMask, disabledMask>(func, *archetype);
		}
	}

	template<typename... _Extra, typename _Func>
	inline void world::query(_Func&& func)
	{
		apply_to_qualifying_entities(details::to_query_func(std::forward<_Func>(func)), ecs::pack<_Extra...>());
	}

	template<typename... _Extra, typename _Func>
	inline void world::query_mutable(_Func&& func)
	{
		apply_to_qualifying_entities_mutable(details::to_query_func(std::forward<_Func>(func)), ecs::pack<_Extra...>());
	}
	
	template<typename... _Extra>
	inline size_t world::count()
	{
		size_t count = 0;

		auto archetype = _archetypes.begin(), endArchetype = _archetypes.end();
		for (; archetype != endArchetype; ++archetype)
		{
			if (config::registry::template qualifies<_Extra...>(archetype->component_mask()))
				count += archetype->size();
		}

		return count;
	}
}
