// Stiletto Online Hub — alternate layout mockups (hub-menu-alt-column.xml and
// hub-menu-alt-roster.xml). Sample data only: nothing is sent to the game, so
// the layouts can be judged before either replaces hub-menu.xml.
//
// Keys: Up/Down move the focus, Enter/A opens (column: the row's flyout),
// Escape/B backs out. Roster: Right/RB moves to the party, Left/LB back.
// Screenshot states through ui_eval: HubAlt.Show(name), name being
//   column: "list", "quickplay", "cabinets", "servers", "clubs", "card"
//   roster: "list", "roster", "search"

var HubAlt = ( function ()
{
	var root = $( "#Root" );
	var isColumn = root.BHasClass( "alt-column" );

	// --- sample data ---------------------------------------------------------------

	var ACTIVITIES = [
		{ id: "quickplay", lbl: "QUICK PLAY", val: "Casual Duel (1v1)", rsVal: "CASUAL DUEL",
			help: "Queue for a ranked-free casual set. First to 2 games, rematch after.",
			art: "DUEL ALLEY", artSub: "CASUAL DUEL  ·  1V1  ·  FT2" },
		{ id: "cabinets", lbl: "DUEL CABINETS", val: "3 of 8 free", rsVal: "3 OF 8 FREE",
			help: "Sit at a cabinet for an unrecorded set, or queue behind a game in progress.",
			art: "CABINET ROW", artSub: "8 CABINETS  ·  UNRECORDED" },
		{ id: "servers", lbl: "NEARBY SERVERS", val: "12  ·  best 18 ms", rsVal: "12  ·  18 MS",
			help: "Dedicated servers from the master list, nearest first.",
			art: "SERVER WING", artSub: "INTERNET  ·  LAN" },
		{ id: "private", lbl: "PRIVATE ROOMS", val: "Create or join by code", rsVal: "CODE OR LAN",
			help: "Host a room with a 6-character code, or join one by code or address.",
			art: "PRIVATE GATE", artSub: "ROOM CODE  ·  LAN LOBBY" },
		{ sep: true },
		{ id: "clubs", lbl: "CLUBS", val: "[SOCAL] Night Owls  ·  4 on", rsVal: "[SOCAL]  4 ON",
			help: "Your proximity club: roster, club chat and warps to clubmates.",
			art: "CLUBS BOARD", artSub: "[SOCAL] NIGHT OWLS" },
		{ id: "card", lbl: "FIGHTER CARD", val: "2 sets  ·  1 - 1", rsVal: "1 - 1",
			help: "Your record: active days, sets, results and most played heroes.",
			art: "FIGHTER CARD", artSub: "HOSTY" },
		{ sep: true },
		{ id: "settings", lbl: "SETTINGS", val: "", rsVal: "",
			help: "Controls, video, audio and network settings.",
			art: "SETTINGS", artSub: "" }
	];

	var FLYOUTS = {
		quickplay: {
			items: [
				{ lbl: "CASUAL DUEL  1V1", val: "14 searching" },
				{ lbl: "2V2 TAG", val: "Not ready yet", dim: true },
				{ lbl: "SPARRING PIT", val: "6 inside" },
				{ lbl: "TRAINING", val: "duel_alley" },
				{ lbl: "AFTER A SET", val: "Search again" }
			],
			focus: 0,
			desc: "1v1, first to 2 games, blind hero pick. Rematch, counterpick or leave after each set.",
			detail: function ( d )
			{
				title( d, "CASUAL DUEL", "Bulwark Live  ·  NA-West" );
				line( d, "SEARCHING NOW", "14 players" );
				line( d, "ESTIMATED WAIT", "0:40" );
				line( d, "YOUR PING", "18 ms" );
				line( d, "FORMAT", "FT2  ·  blind pick" );
				line( d, "RECORDED", "Fighter Card" );
				actions( d, [ [ "SEARCH", true ], [ "PARTY ONLY", false ] ] );
			}
		},
		cabinets: {
			items: [
				{ lbl: "CABINET #1", val: "Kaz vs Mira  ·  G2" },
				{ lbl: "CABINET #2", val: "Lune waiting" },
				{ lbl: "CABINET #3", val: "Free" },
				{ lbl: "CABINET #4", val: "Free" },
				{ lbl: "CABINET #5", val: "Ash vs Pell  ·  G1" },
				{ lbl: "CABINET #6", val: "Free" },
				{ lbl: "CABINET #7", val: "Out of order", dim: true },
				{ lbl: "CABINET #8", val: "Rook vs Ivo  ·  G3" }
			],
			focus: 1,
			desc: "Lune is waiting for an opponent. Sit down to start an unrecorded set.",
			detail: function ( d )
			{
				title( d, "CABINET #2", "Cabinet Row  ·  unrecorded casual set" );
				seat( d, "SEAT 1", "Lune", "[SOCAL]" );
				seat( d, "SEAT 2", "Open", "" );
				line( d, "FORMAT", "FT2  ·  rematch loop" );
				line( d, "SPECTATORS", "2" );
				actions( d, [ [ "SIT DOWN", true ], [ "WARP THERE", false ], [ "SPECTATE", false ] ] );
			}
		},
		servers: {
			items: [
				{ lbl: "STILETTO NA-WEST #1", val: "18 ms  ·  6/12" },
				{ lbl: "SOCAL DUEL HOUSE", val: "24 ms  ·  9/16" },
				{ lbl: "STILETTO NA-WEST #2", val: "31 ms  ·  2/12" },
				{ lbl: "PNW NIGHT ARENA", val: "47 ms  ·  11/16" },
				{ lbl: "TOMBOY PRINCESS DM", val: "63 ms  ·  4/8" },
				{ lbl: "SHOW ALL  ( 12 )", val: "" }
			],
			focus: 0,
			desc: "Internet servers, nearest first. Press X to switch to LAN.",
			detail: function ( d )
			{
				title( d, "STILETTO NA-WEST #1", "Dedicated  ·  duel_alley" );
				line( d, "PING", "18 ms" );
				line( d, "PLAYERS", "6 / 12" );
				line( d, "MODE", "Arena duel queue" );
				line( d, "REGION", "NA-West" );
				actions( d, [ [ "JOIN", true ], [ "REFRESH", false ], [ "LAN", false ] ] );
			}
		},
		clubs: {
			items: [
				{ lbl: "[SOCAL] NIGHT OWLS", val: "4 on  ·  yours" },
				{ lbl: "CLUB CHAT", val: "3 new" },
				{ lbl: "WARP TO CLUBMATE", val: "Lune" },
				{ lbl: "NEARBY CLUBS", val: "7 in NA-West" },
				{ lbl: "LEAVE CLUB", val: "" }
			],
			focus: 0,
			desc: "SoCal scene club, ranked by relay ping and members nearby.",
			detail: function ( d )
			{
				title( d, "[SOCAL] NIGHT OWLS", "NA-West  ·  12 members  ·  4 online" );
				seat( d, "ONLINE", "Lune", "Cabinet #2" );
				seat( d, "ONLINE", "Kaz", "Cabinet #1" );
				seat( d, "ONLINE", "Mira", "Cabinet #1" );
				seat( d, "ONLINE", "Pell", "Sparring Pit" );
				actions( d, [ [ "WARP", true ], [ "CHAT", false ] ] );
			}
		},
		card: {
			items: [
				{ lbl: "MY CARD", val: "Hosty" },
				{ lbl: "RECENT SETS", val: "2" },
				{ lbl: "MOST PLAYED", val: "Archstiletto" },
				{ lbl: "CONDUCT", val: "Good" }
			],
			focus: 0,
			desc: "Your card is what other players see when they walk up to you.",
			detail: function ( d )
			{
				title( d, "HOSTY", "Fighter Card  ·  NA-West" );
				line( d, "ACTIVE DAYS", "1" );
				line( d, "SETS PLAYED", "2" );
				line( d, "WON - LOST", "1 - 1" );
				line( d, "COMPLETION", "100%" );
				line( d, "MOST PLAYED", "Archstiletto 1  ·  Collier 1" );
			}
		}
	};
	FLYOUTS.private = {
		items: [
			{ lbl: "CREATE ONLINE ROOM", val: "Room code" },
			{ lbl: "CREATE LAN LOBBY", val: "Local network" },
			{ lbl: "JOIN BY CODE", val: "ABCD12" },
			{ lbl: "JOIN BY ADDRESS", val: "IP:port" }
		],
		focus: 0,
		desc: "Opens the pre-game lobby with a 6-character code you can share.",
		detail: function ( d )
		{
			title( d, "PRIVATE ROOM", "Custom rules  ·  up to 8" );
			line( d, "CODE", "Made when you host" );
			line( d, "PARTY", "Comes with you" );
			actions( d, [ [ "CREATE", true ] ] );
		}
	};
	FLYOUTS.settings = { items: [ { lbl: "CONTROLS", val: "" }, { lbl: "VIDEO", val: "" }, { lbl: "AUDIO", val: "" }, { lbl: "NETWORK", val: "" } ], focus: 0,
		desc: "Opens the settings page.", detail: function ( d ) { title( d, "SETTINGS", "" ); } };

	var PARTY = [
		{ name: "Hosty", where: "Leader", tag: "SOCAL" },
		{ name: "Guesty", where: "Lounge", tag: "" },
		{ open: true },
		{ open: true }
	];
	var CLUBMATES = [
		{ name: "Lune", where: "Cabinet #2" },
		{ name: "Kaz", where: "Cabinet #1  ·  G2" },
		{ name: "Mira", where: "Cabinet #1  ·  G2" },
		{ name: "Pell", where: "Sparring Pit" }
	];
	var CARDS = {
		Hosty: { meta: "[SOCAL] Night Owls  ·  Party leader  ·  NA-West",
			stats: [ [ "ACTIVE DAYS", "1" ], [ "SETS PLAYED", "2" ], [ "WON - LOST", "1 - 1" ], [ "COMPLETION", "100%" ], [ "MOST PLAYED", "Archstiletto" ], [ "CONDUCT", "Good" ] ] },
		Guesty: { meta: "No club  ·  In the lounge  ·  NA-West",
			stats: [ [ "ACTIVE DAYS", "3" ], [ "SETS PLAYED", "9" ], [ "WON - LOST", "5 - 4" ], [ "COMPLETION", "89%" ], [ "MOST PLAYED", "Collier" ], [ "CONDUCT", "Good" ] ] }
	};

	// --- small builders --------------------------------------------------------------

	function mk( type, parent, cls, text )
	{
		var o = { class: cls, hittest: "false" };
		if ( text !== undefined )
			o.text = text;
		return $.CreatePanel( type, parent, "", o );
	}
	function title( d, t, sub )
	{
		mk( "Label", d, "det-title", t );
		mk( "Label", d, "det-sub", sub );
	}
	function line( d, l, v )
	{
		var r = mk( "Panel", d, "det-line" );
		mk( "Label", r, "det-lbl", l );
		mk( "Label", r, "det-val", v );
	}
	function seat( d, l, name, tag )
	{
		var r = mk( "Panel", d, "seat" + ( name === "Open" ? " is-open" : "" ) );
		mk( "Label", r, "tag", l );
		mk( "Label", r, "seat-name", name );
		if ( tag )
			mk( "Label", r, "tag", tag );
	}
	function actions( d, list )
	{
		var r = mk( "Panel", d, "det-actions" );
		list.forEach( function ( a )
		{
			var c = mk( "Panel", r, "chip" + ( a[ 1 ] ? " is-on" : "" ) );
			mk( "Label", c, "chip-lbl", a[ 0 ] );
		} );
	}
	function clear( p ) { p.RemoveAndDeleteChildren(); }

	var rows = ACTIVITIES.filter( function ( a ) { return !a.sep; } );
	var focus = 0;
	var searching = false;

	// =================================================================================
	// A. column with flyouts
	// =================================================================================

	var ROW_TOP = 228;    // y of the first row in the 1080 design (checked against a render)
	var rowPanels = [];
	var flyOpen = null;
	var flyFocus = 0;

	function buildColumn()
	{
		var list = $( "#Rows" );
		clear( list );
		rowPanels = [];
		ACTIVITIES.forEach( function ( a )
		{
			if ( a.sep )
			{
				mk( "Panel", list, "row-sep" );
				return;
			}
			var i = rowPanels.length;
			var r = $.CreatePanel( "Button", list, "", { class: "row", hittest: "true" } );
			mk( "Label", r, "row-lbl", a.lbl + ( a.val ? ":" : "" ) );
			mk( "Label", r, "row-val", a.val );
			r.SetPanelEvent( "onmouseover", function () { if ( !flyOpen ) setFocus( i ); } );
			r.SetPanelEvent( "onactivate", function () { setFocus( i ); openFly(); } );
			rowPanels.push( r );
		} );
		renderColumn();
	}

	function renderColumn()
	{
		rowPanels.forEach( function ( r, i )
		{
			r.SetHasClass( "is-focus", i === focus );
			r.SetHasClass( "is-search", searching && rows[ i ].id === "quickplay" );
		} );
		if ( searching )
			rowPanels[ 0 ].GetChild( 1 ).text = "Searching  0:42";
		$( "#ColState" ).text = searching ? "Searching for Casual Duel  ·  0:42" : "Ready";
		$( "#ColHelp" ).text = rows[ focus ].help;
		$( "#SearchRibbon" ).SetHasClass( "hidden", !searching );
		$( "#RibbonText" ).text = "SEARCHING  CASUAL DUEL  0:42";
	}

	function rowY( i )
	{
		// rows sit inside #Rows; the separators are 13 px (1 + 2 x 6 margin)
		var y = ROW_TOP, n = 0;
		for ( var k = 0; k < ACTIVITIES.length; k++ )
		{
			if ( ACTIVITIES[ k ].sep ) { y += 13; continue; }
			if ( n === i ) return y;
			y += 44;
			n++;
		}
		return y;
	}

	function openFly()
	{
		var id = rows[ focus ].id;
		var f = FLYOUTS[ id ];
		if ( !f )
			return;
		flyOpen = id;
		flyFocus = f.focus;
		var fly = $( "#Flyout" );
		// ODST: the flyout's top moves so its tab lands on the row that opened it;
		// clamp so the 520 px body stays on screen
		var y = rowY( focus );
		var top = Math.min( y, 1080 - 520 - 40 );
		fly.style.transform = "translateY( " + top + "px )";
		$( "#FlyTab" ).style.transform = "translateY( " + ( y - top ) + "px )";
		$( "#FlyTabText" ).text = rows[ focus ].lbl + ":";
		renderFly();
		fly.RemoveClass( "hidden" );
	}

	function renderFly()
	{
		var f = FLYOUTS[ flyOpen ];
		var list = $( "#FlyList" );
		clear( list );
		f.items.forEach( function ( it, i )
		{
			var r = $.CreatePanel( "Button", list, "", { class: "fly-item" + ( i === flyFocus ? " is-focus" : "" ) + ( it.dim ? " is-dim" : "" ), hittest: "true" } );
			mk( "Label", r, "fly-item-lbl", it.lbl );
			mk( "Label", r, "fly-item-val", it.val );
			r.SetPanelEvent( "onmouseover", function () { if ( flyFocus !== i ) { flyFocus = i; renderFly(); } } );
		} );
		$( "#FlyDesc" ).text = f.desc;
		var d = $( "#FlyDetail" );
		clear( d );
		f.detail( d );
	}

	function closeFly()
	{
		flyOpen = null;
		$( "#Flyout" ).AddClass( "hidden" );
	}

	// =================================================================================
	// B. roster split
	// =================================================================================

	var rsRowPanels = [];
	var rosterFocus = -1;     // -1: activities list focused

	function buildRoster()
	{
		var list = $( "#RsRows" );
		clear( list );
		rsRowPanels = [];
		rows.forEach( function ( a, i )
		{
			var r = $.CreatePanel( "Button", list, "", { class: "rs-row", hittest: "true" } );
			mk( "Label", r, "rs-row-lbl", a.lbl );
			mk( "Label", r, "rs-row-val", a.rsVal );
			r.SetPanelEvent( "onmouseover", function () { if ( rosterFocus < 0 ) setFocus( i ); } );
			rsRowPanels.push( r );
		} );
		renderRoster();
	}

	function playerRow( parent, p, focused )
	{
		var r = mk( "Panel", parent, "rs-pl" + ( p.open ? " is-open" : "" ) + ( focused ? " is-focus" : "" ) );
		if ( p.open )
		{
			mk( "Label", r, "rs-pl-name", "Open" );
			return;
		}
		var ic = mk( "Panel", r, "rs-ico" );
		mk( "Label", ic, "", "CARD" );
		mk( "Label", r, "rs-pl-name", p.name );
		mk( "Label", r, "rs-pl-where", p.where );
	}

	function renderRoster()
	{
		var a = rows[ focus ];
		rsRowPanels.forEach( function ( r, i )
		{
			r.SetHasClass( "is-focus", rosterFocus < 0 && i === focus );
			r.SetHasClass( "is-search", searching && rows[ i ].id === "quickplay" );
			if ( rows[ i ].id === "quickplay" )
				r.GetChild( 1 ).text = searching ? "SEARCHING  0:42" : rows[ i ].rsVal;
		} );
		$( "#ActTitle" ).text = a.lbl;
		$( "#ArtText" ).text = a.art;
		$( "#ArtSub" ).text = a.artSub;
		$( "#RsHelp" ).text = a.help;
		$( "#RsState" ).text = searching ? "Searching for Casual Duel" : "Ready";

		var party = $( "#Party" );
		clear( party );
		PARTY.forEach( function ( p, i ) { playerRow( party, p, rosterFocus === i ); } );
		party.SetHasClass( "is-focus", rosterFocus >= 0 );
		var cm = $( "#Clubmates" );
		clear( cm );
		CLUBMATES.forEach( function ( p ) { playerRow( cm, p, false ); } );

		$( "#Queue" ).SetHasClass( "is-search", searching );
		$( "#QueueDot" ).SetHasClass( "is-search", searching );
		$( "#QueueDot" ).SetHasClass( "is-online", !searching );
		$( "#QueueTitle" ).text = searching ? "SEARCHING  CASUAL DUEL" : "NOT SEARCHING";
		$( "#QueueTime" ).text = searching ? "0:42" : "";
		$( "#QueueCount" ).text = "14 SEARCHING";
		$( "#QueueFill" ).style.width = searching ? "60%" : "0%";
		$( "#QueueSub" ).text = searching ? "Estimated wait 1:10  ·  party of 2 stays together" : "Casual Duel: 14 searching  ·  est. wait 0:40";

		var slid = rosterFocus >= 0;
		$( "#Activities" ).SetHasClass( "is-away", slid );
		$( "#Live" ).SetHasClass( "is-slid", slid );
		$( "#Detail" ).SetHasClass( "hidden", !slid );
		$( "#LegendB" ).text = slid ? "Back" : "Close";
		$( "#LegendRB" ).text = slid ? "Activities" : "Party";
		if ( slid )
		{
			var p = PARTY[ rosterFocus ];
			var c = CARDS[ p.name ];
			$( "#DetName" ).text = p.name.toUpperCase();
			$( "#DetMeta" ).text = c.meta;
			var st = $( "#DetStats" );
			clear( st );
			c.stats.forEach( function ( s )
			{
				var b = mk( "Panel", st, "stat" );
				mk( "Label", b, "stat-lbl", s[ 0 ] );
				mk( "Label", b, "stat-num", s[ 1 ] );
			} );
			var f = mk( "Panel", st, "stat" );
			mk( "Label", f, "stat-lbl", "RECENT FORM" );
			var fr = mk( "Panel", f, "form-row" );
			[ "W", "L" ].forEach( function ( x ) { var cell = mk( "Panel", fr, "form-cell " + x ); mk( "Label", cell, "", x ); } );
		}
	}

	// =================================================================================

	function setFocus( i )
	{
		focus = Math.max( 0, Math.min( rows.length - 1, i ) );
		if ( isColumn ) renderColumn(); else renderRoster();
	}

	function show( state )
	{
		searching = false;
		if ( isColumn )
		{
			closeFly();
			if ( state === "list" || !state )
			{
				focus = 0;
				renderColumn();
				return;
			}
			for ( var i = 0; i < rows.length; i++ )
				if ( rows[ i ].id === state )
					focus = i;
			renderColumn();
			openFly();
			return;
		}
		rosterFocus = -1;
		focus = 0;
		if ( state === "roster" )
			rosterFocus = 0;
		if ( state === "search" )
			searching = true;
		renderRoster();
	}

	Bulwark.On( "key", function ( e )
	{
		if ( !e || !e.down ) return;
		var k = e.key;
		if ( isColumn )
		{
			if ( flyOpen )
			{
				var n = FLYOUTS[ flyOpen ].items.length;
				if ( k === "ArrowUp" ) { flyFocus = ( flyFocus + n - 1 ) % n; renderFly(); }
				else if ( k === "ArrowDown" ) { flyFocus = ( flyFocus + 1 ) % n; renderFly(); }
				else if ( k === "Escape" || k === "b" || k === "ArrowLeft" ) closeFly();
				return;
			}
			if ( k === "ArrowUp" ) setFocus( focus - 1 );
			else if ( k === "ArrowDown" ) setFocus( focus + 1 );
			else if ( k === "Enter" || k === "a" || k === "ArrowRight" ) openFly();
			return;
		}
		if ( rosterFocus >= 0 )
		{
			var m = 2;   // filled party slots
			if ( k === "ArrowUp" ) { rosterFocus = Math.max( 0, rosterFocus - 1 ); renderRoster(); }
			else if ( k === "ArrowDown" ) { rosterFocus = Math.min( m - 1, rosterFocus + 1 ); renderRoster(); }
			else if ( k === "Escape" || k === "b" || k === "ArrowLeft" ) { rosterFocus = -1; renderRoster(); }
			return;
		}
		if ( k === "ArrowUp" ) setFocus( focus - 1 );
		else if ( k === "ArrowDown" ) setFocus( focus + 1 );
		else if ( k === "ArrowRight" ) { rosterFocus = 0; renderRoster(); }
	} );

	if ( isColumn )
	{
		buildColumn();
	}
	else
		buildRoster();

	return {
		Show: show,
		state: function () { return { column: isColumn, focus: focus, fly: flyOpen, roster: rosterFocus, rowTop: ROW_TOP }; }
	};
} )();
