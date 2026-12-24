#pragma once

#include "../config.h"

namespace ecs::details
{
	template<typename _T>
	struct component_row
	{
		// disable RAII: a slot holds a live object only while an entity has it.
		// only the storage knows which slots are in use.
		union
		{
			_T _elements[config::bucket_size];
		};

		component_row() { }
		~component_row() { }

		_T& operator[](size_t index)
		{
			return _elements[index];
		}
	};

	template<typename... _Components>
	struct component_matrix : public component_row<_Components>...
	{
	};
}