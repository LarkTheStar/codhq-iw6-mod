#pragma once

// The mode the client runs the game in. It used to be picked in an HTML window that lived
// here; that window needed ATL and duplicated what the setup utility's Play button already
// does, so the client takes the mode from the command line and defaults to multiplayer.
class launcher final
{
public:
	enum class mode
	{
		none,
		singleplayer,
		multiplayer,
		server,
	};
};
