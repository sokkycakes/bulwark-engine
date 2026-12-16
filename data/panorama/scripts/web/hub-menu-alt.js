// Stiletto Online Hub — alternate layout mockups (hub-menu-alt-column.xml and
// hub-menu-alt-roster.xml). Sample data only: nothing is sent to the game, so
// the layouts can be judged before either replaces hub-menu.xml.
//
// Keys: Up/Down move the focus, Enter/A opens (column: the row's flyout),
// Escape/B backs out. Roster: Right/RB moves to the party, Left/LB back.
// Screenshot states through ui_eval: HubAlt.Show(name), name being
//   column: "list", "quickplay", "cabinets", "servers", "clubs", "card"
//   roster: "list", "roster", "search"
//   tabs:   "play", "social", "servers", "card"
//   dock:   "dock", "dock-cabinets", "wheel"
//   mmo:    "mmo", "mmo-search"
//   social: "social", "social-open"
//   pad:    "pad-walk", "pad", "pad-menu", "pad-chat"

var HubAlt = ( function ()
{
	var root = $( "#Root" );
	var isColumn = root.BHasClass( "alt-column" );
	var isTabs = root.BHasClass( "alt-tabs" );
	var isDock = root.BHasClass( "alt-dock" );
	var isMmo = root.BHasClass( "alt-mmo" );
	var isSocial = root.BHasClass( "alt-social" );
	var isPad = root.BHasClass( "alt-pad" );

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
	// C. fighting-game tabs with tile grids (4 x 3 cells of 380 x 220, 20 px gaps)
	// =================================================================================

	var TABS = [
		{ id: "play", lbl: "PLAY", help: "Casual Duel: 1v1, first to 2 games, blind pick. Rematch, counterpick or leave after.", tiles: [
			{ c: 0, r: 0, w: 2, h: 3, big: true, k: "QUICK PLAY", t: "CASUAL DUEL", v: "1v1  ·  FT2  ·  14 searching  ·  est. 0:40", art: "PLAYLIST ART" },
			{ c: 2, r: 0, w: 1, h: 2, k: "DUEL CABINETS", t: "CABINETS", v: "3 of 8 free", art: "CABINET ROW" },
			{ c: 3, r: 0, w: 1, h: 1, k: "QUICK PLAY", t: "2V2 TAG", v: "Not ready yet", dim: true },
			{ c: 3, r: 1, w: 1, h: 1, k: "PRACTICE", t: "SPARRING PIT", v: "6 inside" },
			{ c: 2, r: 2, w: 1, h: 1, k: "PRIVATE", t: "PRIVATE ROOM", v: "Code or LAN" },
			{ c: 3, r: 2, w: 1, h: 1, k: "PRACTICE", t: "TRAINING", v: "duel_alley" } ] },
		{ id: "social", lbl: "SOCIAL", help: "Your proximity club: roster, club chat and warps to clubmates.", tiles: [
			{ c: 0, r: 0, w: 2, h: 2, big: true, k: "MY CLUB", t: "[SOCAL] NIGHT OWLS", v: "12 members  ·  4 online  ·  3 new messages", art: "CLUB BANNER", badge: "4 ONLINE" },
			{ c: 2, r: 0, w: 1, h: 1, k: "PARTY", t: "MY PARTY", v: "2 / 4  ·  Hosty, Guesty" },
			{ c: 3, r: 0, w: 1, h: 1, k: "WARP", t: "TO CLUBMATE", v: "Lune  ·  Cabinet #2" },
			{ c: 2, r: 1, w: 2, h: 1, k: "LOUNGE", t: "LOUNGE CHAT", v: "Kaz: anyone up for FT3 after this?" },
			{ c: 0, r: 2, w: 1, h: 1, k: "QUICK CHAT", t: "STAMPS", v: "GGs!  ·  Want to duel?" },
			{ c: 1, r: 2, w: 1, h: 1, k: "BROWSE", t: "NEARBY CLUBS", v: "7 in NA-West" },
			{ c: 2, r: 2, w: 2, h: 1, k: "FAST TRAVEL", t: "WARP IN THE HUB", v: "Plaza  ·  Cabinets  ·  Server Wing  ·  Pit  ·  Gate" } ] },
		{ id: "servers", lbl: "SERVERS", help: "Dedicated servers from the master list, nearest first. X switches to LAN.", tiles: [
			{ c: 0, r: 0, w: 2, h: 2, big: true, k: "NEAREST", t: "STILETTO NA-WEST #1", v: "18 ms  ·  6 / 12  ·  arena duel queue", art: "MAP SHOT" },
			{ c: 2, r: 0, w: 1, h: 1, k: "24 MS", t: "SOCAL DUEL HOUSE", v: "9 / 16" },
			{ c: 3, r: 0, w: 1, h: 1, k: "31 MS", t: "NA-WEST #2", v: "2 / 12" },
			{ c: 2, r: 1, w: 1, h: 1, k: "47 MS", t: "PNW NIGHT ARENA", v: "11 / 16" },
			{ c: 3, r: 1, w: 1, h: 1, k: "63 MS", t: "TOMBOY PRINCESS DM", v: "4 / 8" },
			{ c: 0, r: 2, w: 2, h: 1, k: "SOURCE", t: "INTERNET  /  LAN", v: "12 servers  ·  all pings" },
			{ c: 2, r: 2, w: 2, h: 1, k: "BROWSE", t: "SHOW ALL SERVERS", v: "Sort, filter and refresh" } ] },
		{ id: "card", lbl: "CARD", help: "Your Fighter Card is what other players see when they walk up to you.", tiles: [
			{ c: 0, r: 0, w: 2, h: 3, big: true, k: "FIGHTER CARD", t: "HOSTY", v: "[SOCAL] Night Owls  ·  NA-West", art: "AVATAR" },
			{ c: 2, r: 0, w: 1, h: 1, k: "RECORD", t: "1 - 1", v: "won - lost" },
			{ c: 3, r: 0, w: 1, h: 1, k: "SETS", t: "2", v: "100% finished" },
			{ c: 2, r: 1, w: 2, h: 1, k: "MOST PLAYED", t: "ARCHSTILETTO", v: "1 set  ·  Collier 1 set" },
			{ c: 2, r: 2, w: 1, h: 1, k: "CONDUCT", t: "GOOD", v: "No marks" },
			{ c: 3, r: 2, w: 1, h: 1, k: "ACTIVE", t: "1 DAY", v: "since today" } ] }
	];
	var tabIdx = 0, tileFocus = 0;

	function buildTabs()
	{
		var bar = $( "#TabBar" );
		clear( bar );
		TABS.forEach( function ( t, i )
		{
			var b = $.CreatePanel( "Button", bar, "", { class: "tb-tab" + ( i === tabIdx ? " is-on" : "" ), hittest: "true" } );
			mk( "Label", b, "", t.lbl );
			b.SetPanelEvent( "onactivate", function () { tabIdx = i; tileFocus = 0; buildTabs(); } );
		} );
		var tab = TABS[ tabIdx ];
		var g = $( "#Grid" );
		clear( g );
		tab.tiles.forEach( function ( t, i )
		{
			var cls = "tile" + ( t.big ? " is-big" : "" ) + ( i === tileFocus ? " is-focus" : "" ) + ( t.dim ? " is-dim" : "" );
			var p = $.CreatePanel( "Button", g, "", { class: cls, hittest: "true" } );
			p.style.width = ( t.w * 380 + ( t.w - 1 ) * 20 ) + "px";
			p.style.height = ( t.h * 220 + ( t.h - 1 ) * 20 ) + "px";
			p.style.transform = "translate3d( " + ( t.c * 400 ) + "px, " + ( t.r * 240 ) + "px, 0px )";
			mk( "Label", p, "tile-kicker", t.k );
			if ( t.art || t.h > 1 )
			{
				var a = mk( "Panel", p, "tile-art" );
				mk( "Label", a, "", t.art || "" );
			}
			else
				mk( "Panel", p, "tile-spacer" );
			mk( "Label", p, "tile-title", t.t );
			mk( "Label", p, "tile-val", t.v );
			if ( t.badge )
				mk( "Label", p, "tile-badge", t.badge );
			p.SetPanelEvent( "onmouseover", function () { if ( tileFocus !== i ) { tileFocus = i; buildTabs(); } } );
		} );
		$( "#TbHelp" ).text = tab.help;
	}

	// =================================================================================
	// D. bottom dock / radial wheel
	// =================================================================================

	var wheelOn = false;

	function dockCard( d, a )
	{
		clear( d );
		mk( "Label", d, "kicker", a.lbl );
		var f = FLYOUTS[ a.id ];
		if ( a.id === "quickplay" )
		{
			mk( "Label", d, "dk-card-title", "CASUAL DUEL" );
			mk( "Label", d, "det-sub", "1v1  ·  first to 2  ·  blind pick" );
			line( d, "SEARCHING NOW", "14 players" );
			line( d, "ESTIMATED WAIT", "0:40" );
			actions( d, [ [ "SEARCH", true ], [ "MORE MODES", false ] ] );
			return;
		}
		if ( a.id === "cabinets" )
		{
			mk( "Label", d, "dk-card-title", "DUEL CABINETS" );
			mk( "Label", d, "det-sub", "Unrecorded casual sets  ·  3 of 8 free" );
			seat( d, "#1", "Kaz vs Mira", "G2" );
			seat( d, "#2", "Lune waiting", "SIT" );
			seat( d, "#3", "Free", "SIT" );
			actions( d, [ [ "NEAREST FREE", true ], [ "ALL CABINETS", false ] ] );
			return;
		}
		mk( "Label", d, "dk-card-title", a.lbl );
		mk( "Label", d, "det-sub", a.help );
		if ( f )
			f.items.slice( 0, 3 ).forEach( function ( it ) { line( d, it.lbl, it.val ); } );
	}

	function renderDock()
	{
		var bar = $( "#Dock" );
		clear( bar );
		rows.forEach( function ( a, i )
		{
			var s = $.CreatePanel( "Button", bar, "", { class: "dk-slot" + ( i === focus && !wheelOn ? " is-focus" : "" ) + ( searching && a.id === "quickplay" ? " is-search" : "" ), hittest: "true" } );
			mk( "Label", s, "dk-slot-lbl", a.lbl );
			mk( "Label", s, "dk-slot-val", a.id === "quickplay" ? "Casual Duel" : a.id === "private" ? "Code or LAN" : a.id === "clubs" ? "[SOCAL] 4 on" : a.id === "servers" ? "12 · 18 ms" : a.id === "card" ? "1 - 1" : a.val );
			s.SetPanelEvent( "onmouseover", function () { if ( !wheelOn && focus !== i ) { focus = i; renderDock(); } } );
		} );
		var card = $( "#DockCard" );
		card.SetHasClass( "hidden", wheelOn );
		$( "#DockWrap" ).SetHasClass( "hidden", wheelOn );
		$( "#Wheel" ).SetHasClass( "hidden", !wheelOn );
		if ( !wheelOn )
		{
			dockCard( card, rows[ focus ] );
			// centre the card over its slot: bar x 300 + 10 padding, slots 186 apart
			var cx = 300 + 10 + focus * 186 + 93;
			var x = Math.max( 40, Math.min( 1920 - 560, cx - 260 ) );
			card.style.transform = "translate3d( " + x + "px, 0px, 0px )";
			return;
		}
		var w = $( "#WheelItems" );
		clear( w );
		var n = rows.length;
		rows.forEach( function ( a, i )
		{
			var ang = -Math.PI / 2 + i * 2 * Math.PI / n;
			var x = 960 + Math.cos( ang ) * 300 - 110;
			var y = 540 + Math.sin( ang ) * 300 - 42;
			var p = mk( "Panel", w, "wh-item" + ( i === focus ? " is-focus" : "" ) );
			p.style.transform = "translate3d( " + Math.round( x ) + "px, " + Math.round( y ) + "px, 0px )";
			mk( "Label", p, "wh-item-lbl", a.lbl );
			mk( "Label", p, "wh-item-val", a.rsVal || "" );
		} );
		var f = rows[ focus ];
		$( "#WhTitle" ).text = f.lbl;
		$( "#WhVal" ).text = f.val;
		$( "#WhHelp" ).text = f.help;
	}

	// =================================================================================
	// E. MMO-style in-world HUD
	// =================================================================================

	var HOTBAR = [
		{ key: "1", ico: "QP", name: "Duel", id: "quickplay" },
		{ key: "2", ico: "CAB", name: "Cabinet", id: "cabinets" },
		{ key: "3", ico: "SRV", name: "Servers", id: "servers" },
		{ key: "4", ico: "ROOM", name: "Private", id: "private", gap: true },
		{ key: "5", ico: "GG", name: "GGs!" },
		{ key: "6", ico: "1V1?", name: "Duel?" },
		{ key: "7", ico: "WAVE", name: "Emote", gap: true },
		{ key: "8", ico: "PIT", name: "Spar" },
		{ key: "9", ico: "WARP", name: "Warp" },
		{ key: "0", ico: "CARD", name: "Card", id: "card" }
	];
	var MICRO = [ [ "CARD", false ], [ "CLUB", true ], [ "PRTY", false ], [ "SRV", false ], [ "MAP", false ], [ "OPT", false ] ];
	// minimap rooms on a 300 x 300 map: x, y, w, h, label
	var ROOMS = [
		[ 105, 105, 90, 90, "PLAZA" ], [ 20, 20, 130, 70, "CABINETS", true ], [ 160, 20, 120, 70, "SERVERS" ],
		[ 205, 110, 75, 90, "PIT" ], [ 20, 110, 70, 90, "CLUBS" ], [ 105, 215, 90, 65, "GATE" ]
	];
	var PIPS = [ [ 92, 62, "is-me" ], [ 112, 48, "is-club" ], [ 60, 40, "is-club" ], [ 72, 70, "" ], [ 120, 150, "is-party" ],
		[ 230, 150, "is-club" ], [ 150, 140, "" ], [ 200, 50, "" ], [ 240, 60, "" ], [ 45, 150, "" ], [ 160, 240, "" ] ];
	var CHAT = [
		[ "is-sys", "Welcome to Lounge #2 (NA-West). 23 fighters here." ],
		[ "", "Kaz: anyone up for FT3 after this?" ],
		[ "is-club", "[Club] Lune: at cab 2 if anyone wants a set" ],
		[ "", "Mira: gg kaz" ],
		[ "is-party", "[Party] Guesty: ready when you are" ],
		[ "", "Ash: is the 2v2 queue out yet?" ],
		[ "is-sys", "Pell entered the Sparring Pit." ]
	];

	function box( parent, cls, x, y, w, h )
	{
		var b = mk( "Panel", parent, cls );
		if ( w ) b.style.width = w + "px";
		if ( h ) b.style.height = h + "px";
		b.style.transform = "translate3d( " + x + "px, " + y + "px, 0px )";
		return b;
	}

	function renderMmo()
	{
		var hb = $( "#Hotbar" );
		clear( hb );
		var slotX = [], x = 600 + 1 + 6;
		HOTBAR.forEach( function ( h, i )
		{
			var on = !searching && i === 1;
			var sl = $.CreatePanel( "Button", hb, "", { class: "mm-slot" + ( h.gap ? " is-gap" : "" ) + ( on ? " is-on" : "" ) + ( searching && i === 0 ? " is-active" : "" ), hittest: "true" } );
			slotX.push( x );
			x += 64 + ( h.gap ? 18 : 6 );
			if ( searching && i === 0 )
			{
				var cd = mk( "Panel", sl, "mm-slot-cd" );
				mk( "Label", cd, "", "0:42" );
			}
			else
				mk( "Label", sl, "mm-slot-ico", h.ico );
			mk( "Label", sl, "mm-key", h.key );
			mk( "Label", sl, "mm-slot-name", h.name );
		} );

		var mc = $( "#Micro" );
		clear( mc );
		MICRO.forEach( function ( m )
		{
			var b = mk( "Panel", mc, "mm-micro-btn" + ( m[ 1 ] ? " is-alert" : "" ) );
			mk( "Label", b, "", m[ 0 ] );
		} );

		var mp = $( "#Minimap" );
		clear( mp );
		ROOMS.forEach( function ( r )
		{
			var b = box( mp, "mm-room" + ( r[ 5 ] ? " is-here" : "" ), r[ 0 ], r[ 1 ], r[ 2 ], r[ 3 ] );
			mk( "Label", b, "mm-map-lbl", r[ 4 ] );
		} );
		PIPS.forEach( function ( p ) { box( mp, "mm-pip " + p[ 2 ], p[ 0 ], p[ 1 ] ); } );

		var tr = $( "#Tracker" );
		clear( tr );
		function trk( hot, head, lines )
		{
			var t = mk( "Panel", tr, "mm-trk" + ( hot ? " is-hot" : "" ) );
			mk( "Label", t, "mm-trk-head", head );
			lines.forEach( function ( l ) { mk( "Label", t, "mm-trk-line", l ); } );
		}
		if ( searching )
			trk( true, "QUEUE  ·  CASUAL DUEL  0:42", [ "Est. wait 1:10  ·  14 searching", "Party of 2 stays together  ·  Esc to cancel" ] );
		else
			trk( false, "QUEUE  ·  NOT SEARCHING", [ "Press 1 for Casual Duel  ·  est. 0:40" ] );
		trk( !searching, "CABINET ROW  ·  3 OF 8 FREE", [ "#2  Lune waiting for a challenger", "#1  Kaz vs Mira  ·  Game 2" ] );
		trk( false, "CLUB  ·  [SOCAL] NIGHT OWLS", [ "4 online  ·  3 new messages" ] );

		var ch = $( "#ChatLines" );
		clear( ch );
		CHAT.forEach( function ( c ) { mk( "Label", ch, "mm-chat-line " + c[ 0 ], c[ 1 ] ); } );
		if ( searching )
			mk( "Label", ch, "mm-chat-line is-sys", "Searching for Casual Duel. You can keep sparring." );

		$( "#DayFill" ).style.width = "66%";

		// tooltip over the hovered / active hotbar slot
		var old = $( "#MmTip" );
		if ( old ) old.DeleteAsync( 0 );
		var ti = searching ? 0 : 1;
		var tip = $.CreatePanel( "Panel", root, "MmTip", { class: "mm-tip", hittest: "false" } );
		var tx = Math.max( 600, slotX[ ti ] + 32 - 150 );
		tip.style.transform = "translate3d( " + tx + "px, " + ( searching ? 730 : 730 ) + "px, 0px )";
		if ( searching )
		{
			mk( "Label", tip, "mm-tip-title", "CASUAL DUEL" );
			mk( "Label", tip, "mm-tip-line", "Searching  0:42  ·  est. 1:10" );
			mk( "Label", tip, "mm-tip-line", "1v1  ·  first to 2  ·  blind pick" );
			mk( "Label", tip, "mm-tip-line", "Press 1 again to cancel" );
		}
		else
		{
			mk( "Label", tip, "mm-tip-title", "DUEL CABINET" );
			mk( "Label", tip, "mm-tip-line", "Walk to the nearest free cabinet (#3)" );
			mk( "Label", tip, "mm-tip-line", "Unrecorded set  ·  FT2  ·  rematch loop" );
			mk( "Label", tip, "mm-tip-line", "3 of 8 free" );
		}
		$( "#GuestState" ).text = searching ? "IN QUEUE" : "READY";
	}

	// =================================================================================
	// F. social-app / MMO toolbar + lobby chat
	// =================================================================================

	var SHORTCUTS = [
		{ ico: "1V1", lbl: "DUEL", id: "quickplay", icon: "duel" },
		{ ico: "CAB", lbl: "CABINETS", id: "cabinets", icon: "cabinets" },
		{ ico: "SRV", lbl: "SERVERS", id: "servers", icon: "servers" },
		{ ico: "ROOM", lbl: "PRIVATE", id: "private", sep: true, icon: "private" },
		{ ico: "CLUB", lbl: "CLUB", id: "clubs", badge: "3", icon: "club" },
		{ ico: "PRTY", lbl: "PARTY", id: "party", badge: "1", icon: "party" },
		{ ico: "CARD", lbl: "CARD", id: "card", sep: true, icon: "card" },
		{ ico: "GG", lbl: "EMOTES", id: "emotes", icon: "emotes" },
		{ ico: "WARP", lbl: "WARP", id: "warp", icon: "warp" },
		{ ico: "MENU", lbl: "MENU", id: "menu", icon: "menu" }
	];
	var CHATLOG = [
		[ "21:58", "", "", "Welcome to Lounge #2 (NA-West).", true ],
		[ "21:59", "Kaz", "", "anyone up for FT3 after this?" ],
		[ "22:00", "Lune", "is-club", "at cab 2 if anyone wants a set", false, "CABINET #2" ],
		[ "22:01", "Mira", "", "gg kaz" ],
		[ "22:02", "Guesty", "is-party", "ready when you are" ],
		[ "22:03", "Ash", "", "is the 2v2 queue out yet?" ],
		[ "22:04", "Hosty", "is-me", "soon, testing it tonight" ],
		[ "22:05", "", "", "Pell entered the Sparring Pit.", true ]
	];
	var chatOpen = false;

	function renderSocial()
	{
		var sc = $( "#Shortcuts" );
		clear( sc );
		var xs = [], x = 24 + 520 + 24;
		SHORTCUTS.forEach( function ( b, i )
		{
			var on = chatOpen && b.id === "clubs";
			var p = $.CreatePanel( "Button", sc, "", { class: "sc-sc" + ( b.sep ? " is-sep" : "" ) + ( on ? " is-on" : "" ) + ( searching && b.id === "quickplay" ? " is-search" : "" ), hittest: "true" } );
			xs.push( x + 2 );
			x += 88 + ( b.sep ? 20 : 0 );
			var ib = mk( "Panel", p, "sc-sc-ico" );
			if ( searching && b.id === "quickplay" )
				mk( "Label", ib, "sc-ico-time", "0:42" );
			else
				$.CreatePanel( "Image", ib, "", { class: "sc-ico-img", src: "file://{images}/hub-icons/" + b.icon + ".svg", hittest: "false" } );
			mk( "Label", p, "sc-sc-lbl", b.lbl );
			if ( b.badge )
				mk( "Label", p, "sc-badge", b.badge );
		} );

		$( "#QueuePill" ).SetHasClass( "hidden", !searching );

		var chat = $( "#Chat" );
		chat.SetHasClass( "is-open", chatOpen );
		var tabs = $( "#ChatTabs" );
		clear( tabs );
		[ [ "LOUNGE", "is-on" ], [ "CLUB  3", "is-unread" ], [ "PARTY", "" ], [ "WHISPERS  1", "is-unread" ], [ "SYSTEM", "" ] ].forEach( function ( t )
		{
			mk( "Label", tabs, "sc-tab " + t[ 1 ], t[ 0 ] );
		} );
		var log = $( "#ChatLog" );
		clear( log );
		var lines = chatOpen ? CHATLOG : CHATLOG.slice( -5 );
		lines.forEach( function ( l, i )
		{
			var r = mk( "Panel", log, "sc-line" + ( !chatOpen && i < 2 ? " is-old" : "" ) );
			mk( "Label", r, "sc-time", chatOpen ? l[ 0 ] : "" );
			if ( l[ 1 ] )
				mk( "Label", r, "sc-who " + l[ 2 ], l[ 1 ] );
			mk( "Label", r, "sc-msg" + ( l[ 4 ] ? " is-sys" : "" ), l[ 3 ] );
			if ( l[ 5 ] && chatOpen )
				mk( "Label", r, "sc-chip", "WARP  " + l[ 5 ] );
		} );
		if ( searching )
		{
			var r = mk( "Panel", log, "sc-line" );
			mk( "Label", r, "sc-time", chatOpen ? "22:06" : "" );
			mk( "Label", r, "sc-msg is-sys", "Searching for Casual Duel. Chat and spar while you wait." );
		}
		$( "#InputText" ).text = chatOpen ? "gg, warping to cab 2|" : "Say something in Lounge #2...  (Enter)";
		$( "#InputText" ).SetHasClass( "is-typing", chatOpen );

		var pop = $( "#Pop" );
		pop.SetHasClass( "hidden", !chatOpen );
		clear( pop );
		if ( chatOpen )
		{
			mk( "Label", pop, "sc-pop-head", "[SOCAL] NIGHT OWLS  ·  4 ONLINE" );
			[ [ "Lune", "Cabinet #2", "L" ], [ "Kaz", "Cabinet #1", "K" ], [ "Mira", "Cabinet #1", "M" ], [ "Pell", "Sparring Pit", "P" ] ].forEach( function ( m, i )
			{
				var r = mk( "Panel", pop, "sc-pop-row" + ( i === 0 ? " is-focus" : "" ) );
				var h = mk( "Panel", r, "sc-head" );
				mk( "Label", h, "", m[ 2 ] );
				mk( "Label", r, "sc-pop-name", m[ 0 ] );
				mk( "Label", r, "sc-pop-where", m[ 1 ] );
				if ( i === 0 )
					mk( "Label", r, "sc-pop-act", "WARP" );
			} );
			mk( "Panel", pop, "row-sep" );
			[ "CLUB CHAT  ·  3 NEW", "CLUB BOARD", "NEARBY CLUBS" ].forEach( function ( t )
			{
				var r = mk( "Panel", pop, "sc-pop-row" );
				mk( "Label", r, "sc-pop-name", t );
			} );
			var bx = xs[ 4 ] + 42 - 170;
			pop.style.transform = "translate3d( " + bx + "px, 640px, 0px )";
		}
	}

	// =================================================================================
	// G. F for a controller
	// =================================================================================

	var PAD = "file://{images}/hub-icons/pad/";
	var padState = "pad";
	var padFocus = 0;

	function glyph( parent, name, cls )
	{
		return $.CreatePanel( "Image", parent, "", { class: cls || "pd-g", src: PAD + name + ".png", hittest: "false" } );
	}
	function hint( parent, g, text )
	{
		var h = mk( "Panel", parent, "pd-hint" );
		glyph( h, g );
		mk( "Label", h, "pd-hint-lbl", text );
		return h;
	}
	function hints( parent, list )
	{
		clear( parent );
		list.forEach( function ( h ) { hint( parent, h[ 0 ], h[ 1 ] ); } );
	}

	function renderPad()
	{
		var walk = padState === "pad-walk";
		var chat = padState === "pad-chat";
		var menu = padState === "pad-menu";

		// toolbar
		var bar = $( "#Bar" );
		bar.SetHasClass( "is-hidden", walk );
		var left = $( "#BarLeft" );
		clear( left );
		hint( left, "view", "CHAT" );
		mk( "Label", left, "pd-chan", "  LOUNGE #2" );

		var strip = $( "#Strip" );
		clear( strip );
		glyph( strip, "lb" );
		var xs = [], x = 398 + 60;
		SHORTCUTS.forEach( function ( b, i )
		{
			var f = !chat && i === padFocus;
			var p = mk( "Panel", strip, "pd-sc" + ( b.sep ? " is-sep" : "" ) + ( f ? " is-focus" : "" ) + ( chat ? " is-dim" : "" ) );
			xs.push( x );
			x += 96 + ( b.sep ? 20 : 0 );
			if ( searching && b.id === "quickplay" )
				mk( "Label", p, "sc-ico-time", "0:42" );
			else
				$.CreatePanel( "Image", p, "", { class: "sc-ico-img", src: "file://{images}/hub-icons/" + b.icon + ".svg", hittest: "false" } );
			mk( "Label", p, "pd-sc-lbl", b.lbl );
			if ( b.badge )
				mk( "Label", p, "sc-badge", b.badge );
		} );
		glyph( strip, "rb" );

		hints( $( "#BarHints" ), chat ? [ [ "b", "CLOSE CHAT" ] ] :
			menu ? [ [ "b", "BACK" ] ] :
			[ [ "a", searching && padFocus === 0 ? "QUEUE" : "OPEN" ], [ "b", "CLOSE" ] ] );

		// walking: only prompts
		var w = $( "#Walk" );
		w.SetHasClass( "is-on", walk );
		clear( w );
		if ( walk )
		{
			var wi = mk( "Panel", w, "pd-walk-in" );
			hint( wi, "lb", "HUB MENU" );
			hint( wi, "view", "CHAT" );
			hint( wi, "dpad", "QUICK CHAT" );
			hint( wi, "a", "TALK / SIT" );
		}

		var q = $( "#QueuePill" );
		q.SetHasClass( "hidden", !searching );
		q.SetHasClass( "is-walk", walk );

		// chat
		var c = $( "#Chat" );
		c.SetHasClass( "is-open", chat );
		c.SetHasClass( "is-walk", walk );
		var tabs = $( "#ChatTabs" );
		clear( tabs );
		if ( chat )
		{
			glyph( tabs, "lb" );
			[ [ "LOUNGE", "is-on" ], [ "CLUB  3", "is-unread" ], [ "PARTY", "" ], [ "WHISPER  1", "is-unread" ] ].forEach( function ( t )
			{
				mk( "Label", tabs, "pd-tab " + t[ 1 ], t[ 0 ] );
			} );
			glyph( tabs, "rb" );
		}
		var log = $( "#ChatLog" );
		clear( log );
		var lines = chat ? CHATLOG.slice( -7 ) : CHATLOG.slice( -4 );
		lines.forEach( function ( l, i )
		{
			var r = mk( "Panel", log, "sc-line" + ( !chat && i < 2 ? " is-old" : "" ) );
			if ( chat )
				mk( "Label", r, "sc-time", l[ 0 ] );
			if ( l[ 1 ] )
				mk( "Label", r, "sc-who " + l[ 2 ], l[ 1 ] );
			mk( "Label", r, "sc-msg" + ( l[ 4 ] ? " is-sys" : "" ), l[ 3 ] );
		} );

		var qk = $( "#Quick" );
		clear( qk );
		if ( chat )
		{
			mk( "Label", qk, "pd-quick-head", "QUICK CHAT" );
			glyph( qk, "dpad", "pd-quick-dpad" );
			[ [ "GG!", 262, 12, true ], [ "ANOTHER SET?", 344, 80 ], [ "ON MY WAY", 246, 146 ], [ "NICE ONE", 104, 80 ] ].forEach( function ( o )
			{
				var p = mk( "Panel", qk, "pd-quick-opt" + ( o[ 3 ] ? " is-focus" : "" ) );
				mk( "Label", p, "pd-quick-lbl", o[ 0 ] );
				p.style.transform = "translate3d( " + o[ 1 ] + "px, " + o[ 2 ] + "px, 0px )";
			} );
		}
		hints( $( "#ChatHints" ), chat ? [ [ "a", "SEND" ], [ "y", "KEYBOARD" ], [ "x", "EMOTE" ], [ "lstick", "SCROLL" ] ] : [] );

		// pop-up menu
		var pop = $( "#Pop" );
		pop.SetHasClass( "hidden", !menu );
		clear( pop );
		if ( menu )
		{
			mk( "Label", pop, "sc-pop-head", "[SOCAL] NIGHT OWLS  ·  4 ONLINE" );
			[ [ "Lune", "Cabinet #2", "L" ], [ "Kaz", "Cabinet #1", "K" ], [ "Mira", "Cabinet #1", "M" ], [ "Pell", "Sparring Pit", "P" ] ].forEach( function ( m, i )
			{
				var r = mk( "Panel", pop, "sc-pop-row" + ( i === 0 ? " is-focus" : "" ) );
				var h = mk( "Panel", r, "sc-head" );
				mk( "Label", h, "", m[ 2 ] );
				mk( "Label", r, "sc-pop-name", m[ 0 ] );
				mk( "Label", r, "sc-pop-where", m[ 1 ] );
			} );
			mk( "Panel", pop, "row-sep" );
			[ "CLUB CHAT  ·  3 NEW", "CLUB BOARD", "NEARBY CLUBS" ].forEach( function ( t )
			{
				var r = mk( "Panel", pop, "sc-pop-row" );
				mk( "Label", r, "sc-pop-name", t );
			} );
			var ft = mk( "Panel", pop, "pd-pop-foot" );
			hint( ft, "a", "WARP" );
			hint( ft, "x", "MESSAGE" );
			hint( ft, "y", "PROFILE" );
			var bx = xs[ padFocus ] + 48 - 210;
			pop.style.transform = "translate3d( " + bx + "px, 404px, 0px )";
		}
	}

	// =================================================================================

	function setFocus( i )
	{
		focus = Math.max( 0, Math.min( rows.length - 1, i ) );
		if ( isColumn ) renderColumn(); else if ( isDock ) renderDock(); else if ( !isTabs ) renderRoster();
	}

	function show( state )
	{
		searching = false;
		if ( isTabs )
		{
			TABS.forEach( function ( t, i ) { if ( t.id === state ) tabIdx = i; } );
			tileFocus = 0;
			buildTabs();
			return;
		}
		if ( isPad )
		{
			padState = state || "pad";
			padFocus = padState === "pad-menu" ? 4 : 0;
			searching = true;
			renderPad();
			return;
		}
		if ( isSocial )
		{
			chatOpen = state === "social-open";
			searching = chatOpen;
			renderSocial();
			return;
		}
		if ( isMmo )
		{
			searching = state === "mmo-search";
			renderMmo();
			return;
		}
		if ( isDock )
		{
			wheelOn = state === "wheel";
			focus = state === "dock-cabinets" ? 1 : 0;
			if ( state === "dock" ) searching = true;
			renderDock();
			return;
		}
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
		if ( isPad )
		{
			var n = SHORTCUTS.length;
			if ( padState === "pad" && k === "ArrowLeft" ) { padFocus = ( padFocus + n - 1 ) % n; renderPad(); }
			else if ( padState === "pad" && k === "ArrowRight" ) { padFocus = ( padFocus + 1 ) % n; renderPad(); }
			return;
		}
		if ( isTabs )
		{
			var nt = TABS[ tabIdx ].tiles.length;
			if ( k === "q" || k === "PageUp" ) { tabIdx = ( tabIdx + TABS.length - 1 ) % TABS.length; tileFocus = 0; buildTabs(); }
			else if ( k === "e" || k === "PageDown" ) { tabIdx = ( tabIdx + 1 ) % TABS.length; tileFocus = 0; buildTabs(); }
			else if ( k === "ArrowRight" || k === "ArrowDown" ) { tileFocus = ( tileFocus + 1 ) % nt; buildTabs(); }
			else if ( k === "ArrowLeft" || k === "ArrowUp" ) { tileFocus = ( tileFocus + nt - 1 ) % nt; buildTabs(); }
			return;
		}
		if ( isDock )
		{
			if ( k === "ArrowLeft" || k === "ArrowUp" ) setFocus( ( focus + rows.length - 1 ) % rows.length );
			else if ( k === "ArrowRight" || k === "ArrowDown" ) setFocus( ( focus + 1 ) % rows.length );
			else if ( k === "w" ) { wheelOn = !wheelOn; renderDock(); }
			return;
		}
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
		buildColumn();
	else if ( isTabs )
		buildTabs();
	else if ( isDock )
		renderDock();
	else if ( isMmo )
		renderMmo();
	else if ( isPad )
		renderPad();
	else if ( isSocial )
		renderSocial();
	else
		buildRoster();

	return {
		Show: show,
		state: function () { return { column: isColumn, focus: focus, fly: flyOpen, roster: rosterFocus, rowTop: ROW_TOP }; }
	};
} )();
