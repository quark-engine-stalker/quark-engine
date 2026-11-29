#pragma once

#include "ai_monster_defs.h"
#include "xrSyncronize.h"

class CBaseMonster;

class CMonsterEnemyMemory
{
	CBaseMonster* monster;
	TTime time_memory;

	xrCriticalSection m_objects_lock;
	ENEMIES_MAP m_objects;

public:
	CMonsterEnemyMemory();
	~CMonsterEnemyMemory();

	void init_external(CBaseMonster* M, TTime mem_time);
	void update();

	// -----------------------------------------------------
	const CEntityAlive* get_enemy();
	const CEntityAlive* get_enemy(SMonsterEnemy& enemy_info);
	SMonsterEnemy get_enemy_info();
	u32 get_enemies_count()
	{
		xrCriticalSectionGuard guard(m_objects_lock);
		return m_objects.size();
	}

	xrCriticalSection& memory_lock() { return m_objects_lock; }
	// Callers must hold memory_lock() while traversing the returned map.
	const ENEMIES_MAP& get_memory() { return m_objects; }

	void clear()
	{
		xrCriticalSectionGuard guard(m_objects_lock);
		m_objects.clear();
	}
	bool remove_links(CObject* O);

	void add_enemy(const CEntityAlive* enemy);
	void add_enemy(const CEntityAlive* enemy, const Fvector& pos, u32 vertex, u32 time);

private:

	void remove_non_actual();

	ENEMIES_MAP_IT find_best_enemy();
};
