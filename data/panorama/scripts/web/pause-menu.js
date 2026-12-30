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
		if ( index !== selected )
			flyClose();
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

	// --- the host flyout: Host Menu opens it beside the list --------------------------
	// (src/client/cl_hostmenu.c answers gethostmenu and does host_action:)
	var HOST = 1;
	var ROW_H = 31.67, VISIBLE = 9;     // pause-menu.css .pm-fly-rows
	var fly = { open: false, level: null, items: [], focus: 0, top: 0, topFocus: 0, info: null, note: "" };
	var flyEl = $( "#Fly" ), flyRows = $( "#FlyRows" ), flyFocus = $( "#FlyFocus" );

	function hostInfo()
	{
		try { return JSON.parse( query( "gethostmenu" ) || "null" ); } catch ( e ) { return null; }
	}
	function act( what )
	{
		return query( "host_action:" + what ) === "ok";
	}
	function nameOf( list, id )
	{
		for ( var i = 0; list && i < list.length; i++ )
			if ( String( list[ i ].id ).toUpperCase() === String( id ).toUpperCase() )
				return list[ i ].name;
		return id;
	}

	// the rows of a level: [ { text, value, chosen, locked, pick } ]
	function levelItems( level )
	{
		var h = fly.info || {};
		if ( level === "maps" )
			return ( h.maps || [] ).map( function ( m )
			{
				return { text: m.name, chosen: m.id === h.map, pick: function () { act( "map " + m.id ); } };
			} );
		if ( level === "rules" )
			return ( h.rulesets || [] ).map( function ( r )
			{
				return { text: r.name, chosen: String( r.id ).toUpperCase() === h.ruleset, locked: r.available === false,
					pick: function () { act( "rules " + r.id ); } };
			} );
		if ( level === "kick" )
		{
			var out = [];
			( h.players || [] ).forEach( function ( p )
			{
				if ( !p.me )
					out.push( { text: p.name, value: p.bot ? "Bot" : "", pick: function ()
					{
						if ( act( "kick " + p.slot ) )
							note( ( p.bot ? "Removed " : "Kicked " ) + p.name + "." );
						refresh( "top" );
					} } );
			} );
			if ( !out.length )
				out.push( { text: "Nobody else is here", locked: true } );
			return out;
		}
		return [
			{ text: "Change Map", value: h.mapTitle || h.map, open: "maps" },
			{ text: "Change Rules", value: nameOf( h.rulesets, h.ruleset ), open: "rules" },
			{ text: "Kick Player", open: "kick" },
			{ text: "Add Bot", pick: function () { if ( act( "addbot" ) ) note( "Bot added." ); } },
			{ text: "Remove Bot", pick: function () { if ( act( "removebot" ) ) note( "Bot removed." ); } },
			{ text: "Restart Map", pick: function () { act( "restart" ); } }
		];
	}

	function note( text )
	{
		fly.note = text;
		$( "#FlyNote" ).text = text;
	}

	function drawHeader()
	{
		var h = fly.info || {};
		$( "#FlyMapName" ).text = h.mapTitle || h.map || "";
		$( "#FlyRules" ).text = String( nameOf( h.rulesets, h.ruleset ) || "" ).toUpperCase();
		$( "#FlyMapArt" ).style.backgroundImage = h.map ? 'url("file://{game}/data/web/lobby-menu/thumbnails/' + h.map + '.png")' : "none";
	}

	function drawRows()
	{
		flyRows.RemoveAndDeleteChildren();
		var n = fly.items.length;
		if ( fly.focus < fly.top ) fly.top = fly.focus;
		if ( fly.focus >= fly.top + VISIBLE ) fly.top = fly.focus - VISIBLE + 1;
		for ( var i = fly.top; i < n && i < fly.top + VISIBLE; i++ )
		{
			var it = fly.items[ i ];
			var row = $.CreatePanel( "Button", flyRows, "", { "class": "pm-row pm-fly-row" + ( it.locked ? " is-off" : "" ) +
				( i === fly.focus ? " is-sel" : "" ) + ( it.chosen ? " is-chosen" : "" ),
				style: "y: " + ( ( i - fly.top ) * ROW_H ).toFixed( 2 ) + "px;" } );
			$.CreatePanel( "Label", row, "", { text: it.text + ( it.open ? "" : "" ), hittest: "false" } );
			if ( it.value )
				$.CreatePanel( "Label", row, "", { "class": "pm-fly-value", text: it.value, hittest: "false" } );
			( function ( k )
			{
				row.SetPanelEvent( "onmouseover", function () { if ( fly.focus !== k ) { fly.focus = k; drawFocus(); markRows(); } } );
				row.SetPanelEvent( "onactivate", function () { $.GetContextPanel().SetFocus(); fly.focus = k; flyAccept(); } );
			} )( i );
		}
		$( "#FlyMore" ).SetHasClass( "pm-hidden", fly.top + VISIBLE >= n );
		$( "#FlyLess" ).SetHasClass( "pm-hidden", fly.top === 0 );
		drawFocus();
	}
	function markRows()
	{
		for ( var c = 0; c < flyRows.GetChildCount(); c++ )
			flyRows.GetChild( c ).SetHasClass( "is-sel", c + fly.top === fly.focus );
	}
	function drawFocus()
	{
		flyFocus.style.transform = "translateY( " + ( ( fly.focus - fly.top ) * ROW_H ).toFixed( 2 ) + "px )";
	}

	function refresh( level, keepFocus )
	{
		fly.info = hostInfo() || fly.info;
		if ( level === "top" && fly.level !== "top" )
			fly.focus = fly.topFocus;
		else if ( !keepFocus )
		{
			fly.focus = 0;
			// a list opens on what's chosen now
			var items = levelItems( level );
			for ( var i = 0; i < items.length; i++ )
				if ( items[ i ].chosen ) fly.focus = i;
		}
		fly.level = level;
		fly.top = 0;
		fly.items = levelItems( level );
		if ( fly.focus >= fly.items.length ) fly.focus = Math.max( 0, fly.items.length - 1 );
		$( "#FlyTitle" ).text = { top: "Host Menu", maps: "Change Map", rules: "Change Rules", kick: "Kick Player" }[ level ];
		drawHeader();
		drawRows();
	}

	function flyOpen()
	{
		if ( fly.open )
			return;
		fly.open = true;
		fly.topFocus = 0;
		note( "" );
		stage.SetHasClass( "fly-open", true );
		refresh( "top" );
	}
	function flyClose()
	{
		if ( !fly.open )
			return;
		fly.open = false;
		stage.SetHasClass( "fly-open", false );
	}
	function flyBack()
	{
		if ( fly.level === "top" )
			flyClose();
		else
			refresh( "top" );
	}
	function flyAccept()
	{
		var it = fly.items[ fly.focus ];
		if ( !it || it.locked )
			return;
		if ( it.open )
		{
			fly.topFocus = fly.focus;
			note( "" );
			refresh( it.open );
		}
		else if ( it.pick )
		{
			it.pick();
			if ( fly.level === "top" )
				refresh( "top", true );
		}
	}
	function flyMove( d )
	{
		var n = fly.items.length, i = fly.focus;
		do { i += d; } while ( i >= 0 && i < n && fly.items[ i ].locked && fly.level !== "kick" );
		if ( i < 0 || i >= n )
			return;
		fly.focus = i;
		drawRows();
	}

	function back()
	{
		if ( fly.open )
			flyBack();
		else
			cbuf( "webcore_closemenu" );
	}

	function activate()
	{
		if ( skip( selected ) )
			return;
		if ( selected === HOST )
			return flyOpen();
		COMMANDS[ selected ].forEach( function ( cmd ) { cbuf( cmd ); } );
	}
	function accept()
	{
		if ( fly.open )
			flyAccept();
		else
			activate();
	}

	Bulwark.On( "key", function ( e )
	{
		if ( !e || !e.down )
			return;
		var key = e.key, bind = String( e.bind || "" ).toUpperCase();
		if ( bind && bind.indexOf( "MOUSE" ) !== 0 && bind.indexOf( "MWHEEL" ) !== 0 )
			setDevice( bind.indexOf( "GP_" ) === 0 );
		var up = key === "ArrowUp" || key === "w" || key === "W" || key === "WheelUp" || bind === "GP_DPAD_UP";
		var down = key === "ArrowDown" || key === "s" || key === "S" || key === "WheelDown" || bind === "GP_DPAD_DOWN";
		var left = key === "ArrowLeft" || key === "a" || key === "A" || bind === "GP_DPAD_LEFT";
		var right = key === "ArrowRight" || key === "d" || key === "D" || bind === "GP_DPAD_RIGHT";
		if ( bind === "GP_START" || bind === "GP_MENU" )
			cbuf( "webcore_closemenu" );
		else if ( fly.open )
		{
			if ( up ) flyMove( -1 );
			else if ( down ) flyMove( 1 );
			else if ( key === "Enter" || key === " " || bind === "GP_A" || ( right && fly.items[ fly.focus ] && fly.items[ fly.focus ].open ) )
				flyAccept();
			else if ( key === "Escape" || bind === "GP_B" || left )
				flyBack();
		}
		else if ( up )
			select( selected - 1, -1 );
		else if ( down )
			select( selected + 1, 1 );
		else if ( key === "Enter" || key === " " || bind === "GP_A" || ( right && selected === HOST ) )
			activate();
		else if ( key === "Escape" || bind === "GP_B" )
			back();
	} );

	select( 0 );

	return {
		Select: select,
		Accept: function () { $.GetContextPanel().SetFocus(); accept(); },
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
