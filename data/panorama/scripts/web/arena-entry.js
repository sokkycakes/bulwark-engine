// The arena join page and Character Select (layout/web/ql-menu/arena-entry.xml),
// the behaviour of Stiletto's data/web/ql-menu/arena-entry.js and the arena
// part of app.js (commit 412425cc). It polls the game's snapshot
// (fte_query "getarena", cvar webcore_arena_snapshot) and sends the same
// actions through "arena_action:<action>"; the picked hero's model comes
// from "arena_preview:<hero>" ($rt:heropreview).
//
// The layout holds the panels; this script only shows, hides and fills them.
var ArenaEntry = ( function ()
{
	var HERO_NAMES = { hero_collier: "Collier", hero_vagrant: "Vagrant", hero_archstiletto: "Archstiletto", hero_juliet: "Juliet" };
	var MODE_TITLES = { archstiletto: "ARCHSTILETTO", freezetag: "FREEZE TAG" };
	var MODE_RULES = { archstiletto: "1 vs many - 2 players to start", freezetag: "2v2 - 4 players to start" };

	var snapshot = null;
	var pickerDismissed = false; // RETURN TO QUEUE: show the join page until the next join
	var hot = null;              // the button under the pointer or the pad's focus
	var draftHero = "";
	var confirmAfter = 0;
	var tilesKey = "";
	var lastPreview = null;
	var message = "", messageUntil = 0;
	var view = "";

	function now() { return Date.now(); }

	function query( request )
	{
		try { return fte_query( request ); }
		catch ( e ) { return ""; }
	}

	function toast( text )
	{
		message = text;
		messageUntil = now() + 1650;
	}

	function action( name )
	{
		if ( name === "join" || name === "play" || name === "choosehero" )
			pickerDismissed = false;
		var ok = false;
		try { ok = JSON.parse( query( "arena_action:" + name ) || "{}" ).ok === true; }
		catch ( e ) {}
		if ( !ok && name !== "close" )
			toast( "Action unavailable" );
		render();
		return ok;
	}

	function preview( id )
	{
		if ( id === lastPreview )
			return;
		lastPreview = id;
		var r = null;
		try { r = JSON.parse( query( "arena_preview:" + id ) || "null" ); }
		catch ( e ) {}
		$( "#HeroModel" ).SetHasClass( "has-model", !!( r && r.ok && r.model ) );
	}

	// --- buttons ------------------------------------------------------------------

	var buttons = {}; // id -> { panel, run(), visible }

	function setHot( id )
	{
		hot = id;
		for ( var k in buttons )
			buttons[k].panel.SetHasClass( "hot", k === hot );
	}

	function addButton( id, panel, run, at )
	{
		buttons[id] = { panel: panel, run: run, visible: true, at: at || [ 0, 0 ] };
		panel.SetPanelEvent( "onactivate", function () { if ( buttons[id] && buttons[id].visible ) buttons[id].run(); } );
		panel.SetPanelEvent( "onmouseover", function () { setHot( id ); } );
		panel.SetPanelEvent( "onmouseout", function () { if ( hot === id ) setHot( null ); } );
	}

	function show( id, on )
	{
		var b = buttons[id];
		if ( !b )
			return;
		b.visible = on;
		b.panel.SetHasClass( "ae-hidden", !on );
		if ( !on && hot === id )
			setHot( null );
	}

	// each state's buttons sit where the Figma file puts them: the slot
	// classes in arena-entry.css
	// centres, for the pad's navigation (Panorama gives scripts no layout boxes)
	var SLOTS = { "slot-primary": [ 744, 509 ], "slot-primary-high": [ 744, 459 ], "slot-second-mid": [ 773, 520 ],
		"slot-second-low": [ 773, 569 ], "slot-spectate": [ 789, 569 ] };

	function place( id, slot, primary, label )
	{
		var p = buttons[id].panel;
		for ( var c in SLOTS )
			p.SetHasClass( c, c === slot );
		buttons[id].at = SLOTS[slot];
		p.SetHasClass( "ae-primary", !!primary );
		if ( label )
			p.GetChild( 0 ).text = label;
		shown[id] = true;
	}

	var shown = {}; // the join page buttons this frame's state shows

	// --- the join page --------------------------------------------------------------

	function drawEntry( a )
	{
		var local = a.local || {};
		var state = Number( local.state || 0 );
		var needsHero = !!local.needsHero;
		var players = Array.isArray( a.players ) ? a.players : [];
		var canReady = state === 0 && !!local.hero && !needsHero;

		$( "#EntryMode" ).text = MODE_TITLES[a.mode] || "DUEL";
		$( "#EntryMap" ).text = a.map || "Connecting...";
		$( "#Player1" ).text = plain( players[0] ) || "Waiting for player";
		$( "#Player2" ).text = plain( players[1] ) || "Waiting for player";

		shown = {};
		placeButtons( a, state, canReady );
		// hidden only when the state drops them, so the pad's focus stays put
		[ "join", "ready", "choosehero", "spectate" ].forEach( function ( id ) { show( id, !!shown[id] ); } );
		if ( !a.active )
		{
			$( "#EntryQueue" ).text = "Waiting for arena state...";
			$( "#EntryRule" ).text = $( "#EntryPhase" ).text = $( "#EntryRound" ).text = "";
			return;
		}
		var count = Math.max( 0, Math.floor( Number( a.readyCount ) || 0 ) );
		$( "#EntryQueue" ).text = count + ( count === 1 ? " player in queue" : " players in queue" );
		$( "#EntryRule" ).text = MODE_RULES[a.mode] || "---";
		$( "#EntryRule" ).SetHasClass( "ae-small", !!MODE_RULES[a.mode] );
		$( "#EntryPhase" ).text = a.phase || "WARMUP";
		$( "#EntryRound" ).text = a.round || "";
	}

	function placeButtons( a, state, canReady )
	{
		if ( !a.active )
			return;
		if ( state === 1 || state === 3 )
		{
			place( "choosehero", "slot-primary", true, "CHOOSE HERO" );
			place( "spectate", "slot-second-low", false, "LEAVE QUEUE" );
		}
		else if ( canReady )
		{
			place( "ready", "slot-primary-high", true );
			place( "choosehero", "slot-second-mid", false, "CHOOSE HERO" );
			place( "spectate", "slot-second-low", false, "LEAVE QUEUE" );
		}
		else
		{
			joinAction = state === 2 ? "play" : "join";
			place( "join", "slot-primary", true );
			place( "spectate", "slot-spectate", false, "SPECTATE" );
		}
	}

	var joinAction = "join";

	// server colour codes (^1 ...) are not drawn
	function plain( s ) { return s == null ? "" : String( s ).replace( /\^[0-9]/g, "" ); }

	// --- Character Select -----------------------------------------------------------

	function heroesOf( a )
	{
		return ( Array.isArray( a.heroes ) ? a.heroes : [] ).filter( function ( h )
		{
			return h && Object.prototype.hasOwnProperty.call( HERO_NAMES, h.id );
		} ).slice( 0, 4 );
	}

	function buildTiles( heroes )
	{
		var key = heroes.map( function ( h ) { return h.id; } ).join( "," );
		if ( key === tilesKey )
			return;
		tilesKey = key;
		for ( var k in buttons )
			if ( k.indexOf( "pick:" ) === 0 )
				delete buttons[k];
		var grid = $( "#HeroGrid" );
		grid.RemoveAndDeleteChildren();
		heroes.forEach( function ( hero, i )
		{
			var x = 143 + ( i % 2 ) * 151.2, y = 219 + Math.floor( i / 2 ) * 67.2;
			var tile = $.CreatePanel( "Button", grid, "", { "class": "ae-tile", style: "position:" + x + "px " + y + "px 0px;", hittest: "true" } );
			var face = $.CreatePanel( "Panel", tile, "", { "class": "ae-tile-face", hittest: "false" } );
			$.CreatePanel( "Label", face, "", { "class": "ae-tile-label", text: hero.id === "hero_juliet" ? "JULIET" : HERO_NAMES[hero.id], hittest: "false" } );
			addButton( "pick:" + hero.id, tile, function ()
			{
				draftHero = hero.id;
				confirmAfter = 0;
				render();
			}, [ x + 66, y + 24 ] );
		} );
	}

	function drawSelect( a )
	{
		var heroes = heroesOf( a );
		buildTiles( heroes );
		if ( view !== "select" || !heroes.some( function ( h ) { return h.id === draftHero; } ) )
		{
			var current = heroes.filter( function ( h ) { return h.id === ( a.local || {} ).hero; } )[0];
			draftHero = ( current || heroes[0] || {} ).id || "";
			confirmAfter = 0;
		}
		heroes.forEach( function ( h ) { buttons["pick:" + h.id].panel.SetHasClass( "picked", h.id === draftHero ); } );
		$( "#NoHeroes" ).SetHasClass( "ae-hidden", heroes.length > 0 );

		$( "#SelectMode" ).text = MODE_TITLES[a.mode] || "DUEL";
		$( "#HeroName" ).text = draftHero ? HERO_NAMES[draftHero] : "";

		var enabled = !!draftHero && now() >= confirmAfter;
		buttons.confirm.panel.SetHasClass( "enabled", enabled );
		preview( draftHero );
	}

	// --- each frame -------------------------------------------------------------------

	var fixture = null; // a test's snapshot (ArenaEntry.fixture), in place of the game's

	function poll()
	{
		if ( fixture )
		{
			snapshot = fixture;
			return;
		}
		var raw = query( "getarena" );
		var s = null;
		try { s = raw ? JSON.parse( raw ) : null; }
		catch ( e ) {}
		snapshot = s && typeof s === "object" && !Array.isArray( s ) ? s : null;
	}

	function render()
	{
		var a = snapshot || {};
		var local = a.local || {};
		var next = a.active && local.needsHero && !pickerDismissed ? "select" : "entry";
		$( "#Entry" ).SetHasClass( "ae-hidden", next !== "entry" );
		$( "#Select" ).SetHasClass( "ae-hidden", next !== "select" );
		$( "#SelectOver" ).SetHasClass( "ae-hidden", next !== "select" );
		show( "confirm", next === "select" );
		show( "returnToQueue", next === "select" );
		for ( var k in buttons )
			if ( k.indexOf( "pick:" ) === 0 )
				show( k, next === "select" );
		if ( next === "select" )
			drawSelect( a );
		else
		{
			drawEntry( a );
			preview( "" );
		}
		view = next;
		$( "#Message" ).text = now() < messageUntil ? message : "";
	}

	function frame()
	{
		poll();
		render();
		$.Schedule( 0.12, frame );
	}

	// --- keys and the pad ---------------------------------------------------------------

	var DIRS = { ArrowUp: [ 0, -1 ], ArrowDown: [ 0, 1 ], ArrowLeft: [ -1, 0 ], ArrowRight: [ 1, 0 ] };

	function visibleButtons()
	{
		var list = [];
		for ( var k in buttons )
			if ( buttons[k].visible )
				list.push( { id: k, x: buttons[k].at[0], y: buttons[k].at[1] } );
		return list;
	}

	// the nearest button that way, as the old page's pad navigation did
	function move( dx, dy )
	{
		var list = visibleButtons(), cur = null;
		if ( !list.length )
			return;
		list.forEach( function ( b ) { if ( b.id === hot ) cur = b; } );
		if ( !cur )
		{
			list.sort( function ( a, b ) { return ( a.y - b.y ) || ( a.x - b.x ); } );
			setHot( list[0].id );
			return;
		}
		var best = null, bestScore = Infinity;
		list.forEach( function ( b )
		{
			if ( b === cur )
				return;
			var ox = b.x - cur.x, oy = b.y - cur.y;
			var along = ox * dx + oy * dy, across = Math.abs( ox * dy ) + Math.abs( oy * dx );
			if ( along <= 0 )
				return;
			var score = along + across * 2;
			if ( score < bestScore )
				bestScore = score, best = b;
		} );
		if ( best )
			setHot( best.id );
	}

	function cycle( step )
	{
		var list = visibleButtons();
		if ( !list.length )
			return;
		list.sort( function ( a, b ) { return ( a.y - b.y ) || ( a.x - b.x ); } );
		var i = 0;
		list.forEach( function ( b, n ) { if ( b.id === hot ) i = n + step; } );
		setHot( list[( i + list.length ) % list.length].id );
	}

	function onKey( e )
	{
		if ( !e || !e.down )
			return;
		if ( DIRS[e.key] )
			move( DIRS[e.key][0], DIRS[e.key][1] );
		else if ( e.key === "Tab" )
			cycle( e.shift ? -1 : 1 );
		else if ( e.key === "Enter" || e.key === " " )
		{
			if ( hot && buttons[hot] && buttons[hot].visible )
				buttons[hot].run();
			else
				move( 0, 1 );
		}
		else if ( e.key === "Escape" )
			action( "close" );
	}

	function init()
	{
		addButton( "join", $( "#BtnJoin" ), function () { action( joinAction ); } );
		addButton( "ready", $( "#BtnReady" ), function () { action( "ready" ); } );
		addButton( "choosehero", $( "#BtnChooseHero" ), function () { action( "choosehero" ); } );
		addButton( "spectate", $( "#BtnSpectate" ), function () { action( "spectate" ); } );
		addButton( "confirm", $( "#BtnConfirm" ), function ()
		{
			if ( !draftHero || now() < confirmAfter )
				return;
			if ( action( "hero:" + draftHero ) )
				confirmAfter = now() + 750;
		}, [ 282, 517 ] );
		addButton( "returnToQueue", $( "#BtnReturn" ), function ()
		{
			pickerDismissed = true;
			preview( "" );
			render();
		}, [ 363, 580 ] );
		addButton( "close", $( "#BtnClose" ), function () { action( "close" ); }, [ 863, 645 ] );
		if ( typeof Bulwark === "object" )
			Bulwark.On( "key", onKey );
		frame();
	}

	init();

	// for tests through ui_eval
	return {
		hover: function ( id ) { setHot( id ); },
		click: function ( id ) { if ( buttons[id] ) buttons[id].run(); },
		key: function ( k ) { onKey( { key: k, down: true } ); },
		view: function () { return view; },
		hot: function () { return hot; },
		fixture: function ( s ) { fixture = s; poll(); render(); }
	};
} )();
