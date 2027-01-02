// The loading screen: cl_webcore.c posts "loading" {map, stage, progress}
// whenever they change, during a blocking load too.
var Loading = (function ()
{
	// Host_Loading's stage names (sv_main.c, cl_main.c, r_main.c) are
	// identifiers; the player reads these. An unknown stage reads LOADING.
	var LABELS = {
		connecting: "Connecting",
		server_world: "Loading the map",
		server_progs: "Starting the game",
		server_entities: "Placing items",
		precache: "Preparing",
		world: "Loading the map",
		world_render: "Preparing the world",
		models: "Loading models",
		sounds: "Loading sounds",
		csprogs: "Starting the game",
		spawning: "Entering the game"
	};

	var map = $( "#LoadingMap" );
	var stage = $( "#LoadingStage" );
	var fill = $( "#LoadingFill" );

	function set( v )
	{
		if ( !v )
			return;
		var p = Math.max( 0, Math.min( 1, Number( v.progress ) || 0 ) );
		map.text = v.map ? v.map : "Loading";
		stage.text = LABELS[ v.stage ] || "Loading";
		fill.style.width = ( p * 100 ).toFixed( 2 ) + "%";
	}

	Bulwark.On( "loading", set );
	return { Set: set };
})();
