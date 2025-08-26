#pragma once

// src includes
#include "AABB.h"
#include "Dots.h"
#include "SpatialGrid.h"
#include "SimpleProfiler.h"

// std includes
#include <vector>
#include <memory>
#include <mutex>


// forward declarations
class DotRenderer;
class QuadTree;
class ThreadPool;


class Game
{
public:
	// Constructor and destructor

	Game(DotRenderer* aRenderer, ThreadPool* threadPool, Timer& timer);
	~Game();

	/*
	* The main update loop for the game. Runs through grid rebuild, updates on dots, collisions and rendering.
	*
	* @param aDeltaTime Deltatime, very useful indeed
	*/
	void Update(float aDeltaTime);

	/*
	* Reduction of wild animal population by selective slaughter. May also increases performance.
	* 
	*/
	void cullDots(Timer& timer);

	/**
	* Processes collisions for all dots. Runs on the thread pool
	*
	* @param timer Timer for benchmarking
	*/
	void processCollisions_threaded(Timer& timer);

	/**
	* Performs collision checks and collision responses. Is thread safe.
	*
	* @param i1 Index of first dot
	* @param i2 Index of other dot
	*/
	void collideDots(size_t i1, size_t i2);

	/**
	Performs collision checks and collision responses with SIMD operations. Is thread safe.

	Should be expanded to handle 4 dots at a time.

	@param i1 The index of the first dot
	@param i2 The index of the second dot
	*/
	void collideDotsSIMD(size_t i1, size_t i2);

private:
	// References

	DotRenderer* renderer;
	Timer& timer;
	ThreadPool* threadPool;

private:
	// Members

	Dots dots;
    SpatialGrid grid;

private:
	// locks editing for dots when checking collisions
    std::vector<std::mutex> dots_mutexes;

};
