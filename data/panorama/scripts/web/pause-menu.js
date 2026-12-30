// Pause menu (port of data/web/pause-menu/app.js) in the lobby's look.
// Every item is an allowlisted cbuf: command. The key stripe shows Xelu's
// prompts for the device in use, as the lobby does (lobby-live.js).
var PauseMenu = (function ()
{
	var COMMANDS = [
		[ "webcore_closemenu" ],
		[ "menu_hostmenu" ],
		[ "menu_changeteam" ],
		[ "menu_callvote" ],
		[ "menu_options" ],
		[ "webcore_leavegame" ]
	];
	var stage = $( "#Stage" );
	var selected = 0;
	// in a Bulwark Live set the host menu, team changes and votes are off,
	// and leaving forfeits the set (src/client/cl_setflow.c)
	var inSet = false;
	var OFF_IN_SET = { 1: true, 2: true, 3: true };
	// rows that are off (dimmed): those above in a set
	var off = {};
	// rows that are gone: Host Menu for anyone whose game isn't the server
	// (the client game publishes _cl_host, src/client/vgui_hostmenu.qc, as
	// the WebCore pause page reads it); the rows below move up
	var gone = {};
	try
	{
		var flow = JSON.parse( fte_query( "getflow" ) || "null" );
		inSet = !!( flow && flow.setgame && !flow.leaving );
		if ( inSet )
		{
			var st = String( flow.arena.set || "" ).split( " " );
			var running = st.length > 5 && st[ 5 ] === "0";
			$( "#Item5" ).GetChild( 0 ).text = running ? "Forfeit Set" : "Leave Set";
			for ( var k in OFF_IN_SET )
				off[ k ] = true;
		}
	} catch ( e ) {}
	try
	{
		if ( String( fte_query( "cvar:_cl_host" ) || "" ) === "0" )
			gone[ 1 ] = true;
	} catch ( e ) {}
	for ( var o in off )
		$( "#Item" + o ).SetHasClass( "is-off", true );
	// each shown row takes the next slot down (pause-menu.css .pm-slot-N)
	var slot = [];
	for ( var n = 0, at = 0; n < COMMANDS.length; n++ )
	{
		var row = $( "#Item" + n );
		if ( gone[ n ] )
		{
			row.SetHasClass( "pm-gone", true );
			slot[ n ] = -1;
			continue;
		}
		slot[ n ] = at;
		row.SetHasClass( "pm-slot-" + at, true );
		at++;
	}
	function skip( i ) { return off[ i ] || gone[ i ]; }

	function cbuf( cmd )
	{
		if ( !cmd || typeof fte_query !== "function" )
			return false;
		try { return fte_query( "cbuf:" + cmd ) === "ok"; } catch ( e ) { return false; }
	}

	function select( index, dir )
	{
		if ( index < 0 ) index = 0;
		if ( index >= COMMANDS.length ) index = COMMANDS.length - 1;
		while ( skip( index ) && index > 0 && index < COMMANDS.length - 1 )
			index += dir || 1;
		if ( skip( index ) )
			return;
		selected = index;
		for ( var i = 0; i < COMMANDS.length; i++ )
		{
			stage.SetHasClass( "sel-" + i, i === slot[ selected ] );
			$( "#Item" + i ).SetHasClass( "is-sel", i === selected );
		}
	}

	// --- prompts: the pad in use, or the keyboard ------------------------------------
	function query( q )
	{
		try { return typeof fte_query === "function" ? String( fte_query( q ) || "" ) : ""; } catch ( e ) { return ""; }
	}
	var pad = null;
	function setDevice( on )
	{
		if ( on === pad )
			return;
		pad = on;
		var set = "file://{images}/glyphs/" + ( query( "cvar:in_padglyphs" ) || "xbox" ) + "/";
		$( "#GlyphSelect" ).SetImage( pad ? set + "south.png" : "file://{images}/hub-icons/kb/enter.png" );
		$( "#GlyphBack" ).SetImage( pad ? set + "east.png" : "file://{images}/hub-icons/kb/esc.png" );
	}
	setDevice( query( "cvar:in_lastdevice" ) === "1" );

	function back() { cbuf( "webcore_closemenu" ); }

	function activate()
	{
		if ( skip( selected ) )
			return;
		COMMANDS[ selected ].forEach( function ( cmd ) { cbuf( cmd ); } );
	}

	Bulwark.On( "key", function ( e )
	{
		if ( !e || !e.down )
			return;
		var key = e.key, bind = String( e.bind || "" ).toUpperCase();
		if ( bind && bind.indexOf( "MOUSE" ) !== 0 && bind.indexOf( "MWHEEL" ) !== 0 )
			setDevice( bind.indexOf( "GP_" ) === 0 );
		if ( key === "ArrowUp" || key === "w" || key === "W" || key === "WheelUp" || bind === "GP_DPAD_UP" )
			select( selected - 1, -1 );
		else if ( key === "ArrowDown" || key === "s" || key === "S" || key === "WheelDown" || bind === "GP_DPAD_DOWN" )
			select( selected + 1, 1 );
		else if ( key === "Enter" || key === " " || bind === "GP_A" )
			activate();
		else if ( key === "Escape" || bind === "GP_B" || bind === "GP_START" || bind === "GP_MENU" )
			back();
	} );

	select( 0 );

	return {
		Select: select,
		Accept: function () { $.GetContextPanel().SetFocus(); activate(); },
		Back: back,
		Click: function ( i )
		{
			// a clicked button keeps focus and Panorama would activate it on
			// Enter too; keys go through the handler above only
			$.GetContextPanel().SetFocus();
			if ( skip( i ) )
				return;
			select( i );
			activate();
		}
	};
})();
