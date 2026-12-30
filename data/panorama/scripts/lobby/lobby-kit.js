// Bulwark lobby template kit: the shared pieces of the console-style party
// lobbies in layout/lobby/ (see docs/spec/ui-lobby-template.md). ISC, see
// LICENSE.
//
// The kit holds no game data. A skin script (lobby-odst.js, lobby-reach.js,
// lobby-mythic.js) builds its screen from these parts and hands its rows,
// pickers and roster to them:
//
//   LobbyKit.make / label / glyph   panels positioned in stage pixels
//   LobbyKit.input                  one key router with a layer stack: the
//                                   top layer (a flyout, a dialog) gets the
//                                   keys, the lobby sits at the bottom
//   LobbyKit.List                   a focus list (wraps, skips, shakes on a
//                                   disabled confirm, mouse hover/click)
//   LobbyKit.hints                  a button-key legend with pad glyphs
//   LobbyKit.Countdown              the start-game countdown (X cancels)
//   LobbyKit.stage                  keeps the 1280 x 720 stage inside the view
//   LobbyKit.hooks                  what the game gets told (Bulwark.Send)
//
// Actions are named words, not keys: up down left right accept back x y
// start lb rb. Keyboard, mouse and pad all map onto them (KEYMAP).
var LobbyKit = ( function ()
{
	// --- panels ---------------------------------------------------------------------

	function css( o )
	{
		var s = "";
		for ( var k in o )
			if ( o[ k ] !== undefined && o[ k ] !== null )
				s += k + ":" + ( typeof o[ k ] === "number" ? o[ k ] + "px" : o[ k ] ) + ";";
		return s;
	}

	// make( "Panel", parent, "cls", { x, y, w, h, style: "...", id, hit } )
	function make( type, parent, cls, o )
	{
		o = o || {};
		var st = css( { x: o.x, y: o.y, width: o.w, height: o.h } ) + ( o.style || "" );
		var props = { "class": cls || "", hittest: o.hit ? "true" : "false" };
		if ( st )
			props.style = st;
		if ( o.text !== undefined )
			props.text = String( o.text );
		if ( o.src )
			props.src = o.src;
		return $.CreatePanel( type, parent, o.id || "", props );
	}

	function label( parent, cls, text, o )
	{
		o = o || {};
		o.text = text;
		return make( "Label", parent, "lk-t " + ( cls || "" ), o );
	}

	// pad glyphs: the Xbox 360 set in images/glyphs/xbox360 (see its README)
	var GLYPHS = { A: "south", B: "east", X: "west", Y: "north", LB: "lb", RB: "rb", LT: "lt", RT: "rt",
		START: "start", BACK: "back", DPAD: "dpad", LS: "lstick", RS: "rstick" };
	// skin.glyph( key, file ) may give another picture ({ src }) or a key cap
	// with its name on it ({ cap }), for another pad or the keyboard
	var skin = { glyph: null };
	function glyph( parent, key, cls )
	{
		var file = GLYPHS[ key ];
		var other = skin.glyph && skin.glyph( key, file ) || {};
		if ( other.cap )
			return label( make( "Panel", parent, "lk-cap " + ( cls || "" ) ), "lk-cap-text", other.cap );
		if ( !file && !other.src )
			return label( parent, "lk-glyph-text " + ( cls || "" ), key );
		return make( "Image", parent, "lk-glyph " + ( cls || "" ), { src: other.src || "file://{images}/glyphs/xbox360/" + file + ".png" } );
	}

	// [ [ "A", "Select" ], ... ] into a row of glyph + text pairs. A third
	// member names an action: clicking the pair does it, for the mouse
	function hints( parent, items )
	{
		parent.RemoveAndDeleteChildren();
		for ( var i = 0; i < items.length; i++ )
		{
			var action = items[ i ][ 2 ];
			var pair = make( action ? "Button" : "Panel", parent, "lk-hint" + ( action ? " lk-hint-button" : "" ), { hit: !!action } );
			glyph( pair, items[ i ][ 0 ] );
			label( pair, "lk-hint-text", items[ i ][ 1 ] );
			if ( action )
				onclick( pair, action );
		}
	}
	function onclick( pair, action ) { pair.SetPanelEvent( "onactivate", function () { act( action ); } ); }

	// --- input ------------------------------------------------------------------------
	// Keys come as Bulwark "key" events ({key, bind, down}). bind is the engine
	// key name, so pads (GP_*) and keyboards both land here.

	var KEYMAP = {
		UPARROW: "up", GP_DPAD_UP: "up", W: "up", KP_UPARROW: "up",
		DOWNARROW: "down", GP_DPAD_DOWN: "down", S: "down", KP_DOWNARROW: "down",
		LEFTARROW: "left", GP_DPAD_LEFT: "left", A: "left", KP_LEFTARROW: "left",
		RIGHTARROW: "right", GP_DPAD_RIGHT: "right", D: "right", KP_RIGHTARROW: "right",
		ENTER: "accept", KP_ENTER: "accept", SPACE: "accept", GP_A: "accept", MOUSE1: "",
		ESCAPE: "back", BACKSPACE: "back", GP_B: "back", MOUSE2: "back",
		X: "x", GP_X: "x", Y: "y", GP_Y: "y", F: "y",
		TAB: "start", GP_START: "start", GP_MENU: "start",
		MWHEELUP: "up", MWHEELDOWN: "down",
		Q: "lb", GP_LSHOULDER: "lb", PGUP: "lb", E: "rb", GP_RSHOULDER: "rb", PGDN: "rb"
	};
	// DOM key names, for synthetic keys (ui_key) that carry no bind
	var DOMMAP = { ArrowUp: "up", ArrowDown: "down", ArrowLeft: "left", ArrowRight: "right", Enter: "accept", " ": "accept",
		Escape: "back", Backspace: "back", Tab: "start" };

	var layers = [];
	var locked = 0;           // input waits while a transition plays
	var log = [];             // the last actions, for tests

	function push( layer ) { layers.push( layer ); }
	function pop( layer )
	{
		var i = layers.lastIndexOf( layer );
		if ( i >= 0 )
			layers.splice( i, 1 );
	}
	function top() { return layers[ layers.length - 1 ]; }

	function act( action )
	{
		if ( !action || locked > 0 )
			return false;
		log.push( action );
		if ( log.length > 32 )
			log.shift();
		for ( var i = layers.length - 1; i >= 0; i-- )
			if ( layers[ i ].on( action ) !== false || layers[ i ].modal )
				return true;
		return false;
	}

	// a page can see the keys first (typing, telling pad from keyboard):
	// true from filter.on( e ) keeps the key from the layers
	var filter = { on: null };

	Bulwark.On( "key", function ( e )
	{
		if ( !e || !e.down )
			return;
		restMouse();
		if ( filter.on && filter.on( e ) )
			return;
		var a = KEYMAP[ ( e.bind || "" ).toUpperCase() ];
		if ( a === undefined )
			a = DOMMAP[ e.key ];
		if ( a === undefined && e.key && e.key.length === 1 )
			a = KEYMAP[ e.key.toUpperCase() ];
		act( a );
	} );

	// hold input for a transition of ms milliseconds
	function lock( ms )
	{
		locked++;
		$.Schedule( ms / 1000, function () { locked = Math.max( 0, locked - 1 ); } );
	}

	// --- List: rows that take focus ---------------------------------------------------
	// opts: rows (panels, built by the skin), wraps, focus, onFocus(i), onConfirm(i),
	// disabled(i), click (one click both focuses and confirms). Focus toggles "focused" on the row; a confirm on a disabled row
	// shakes it.

	function List( opts )
	{
		var self = {
			rows: opts.rows || [],
			focus: opts.focus || 0,
			active: true,
			wraps: opts.wraps !== false
		};

		function disabled( i ) { return opts.disabled ? opts.disabled( i ) : false; }

		self.apply = function ()
		{
			for ( var i = 0; i < self.rows.length; i++ )
				self.rows[ i ].SetHasClass( "focused", self.active && i === self.focus );
			if ( opts.onFocus )
				opts.onFocus( self.focus );
		};
		self.set = function ( i )
		{
			if ( i < 0 || i >= self.rows.length )
				return;
			self.focus = i;
			self.apply();
		};
		self.move = function ( d )
		{
			var n = self.rows.length;
			if ( !n )
				return;
			var i = self.focus;
			for ( var k = 0; k < n; k++ )
			{
				i += d;
				if ( self.wraps )
					i = ( i + n ) % n;
				else if ( i < 0 || i >= n )
					return;
				if ( !opts.skip || !opts.skip( i ) )
					break;
			}
			self.set( i );
		};
		self.confirm = function ()
		{
			var i = self.focus, row = self.rows[ i ];
			if ( disabled( i ) )
			{
				row.RemoveClass( "shake" );
				$.Schedule( 0, function () { row.AddClass( "shake" ); } );
				$.Schedule( 0.25, function () { row.RemoveClass( "shake" ); } );
				return;
			}
			if ( opts.onConfirm )
				opts.onConfirm( i );
		};
		self.setActive = function ( on ) { self.active = on; self.apply(); };
		// mouse: hover moves focus, a click on the focused row confirms
		self.wire = function ( i )
		{
			var row = self.rows[ i ];
			row.SetPanelEvent( "onmouseover", function () { if ( self.active && self.focus !== i && mouseMoved() ) self.set( i ); } );
			row.SetPanelEvent( "onactivate", function ()
			{
				if ( !self.active || locked > 0 )
					return;
				var was = self.focus;
				if ( was !== i )
					self.set( i );
				if ( was === i || opts.click )
					self.confirm();
			} );
		};
		self.add = function ( row ) { self.rows.push( row ); self.wire( self.rows.length - 1 ); return row; };
		for ( var i = 0; i < self.rows.length; i++ )
			self.wire( i );
		return self;
	}

	// only real pointer movement moves focus: a cursor resting since the last
	// key must not steal it when a flyout opens or a list is redrawn under it
	var mouseAt = null, mouseHasMoved = false;
	function restMouse()
	{
		mouseAt = [ Bulwark.MouseX(), Bulwark.MouseY() ];
		mouseHasMoved = false;
	}
	function mouseMoved()
	{
		if ( mouseHasMoved )
			return true;
		var at = [ Bulwark.MouseX(), Bulwark.MouseY() ];
		if ( !mouseAt )
			mouseAt = at;
		else if ( at[ 0 ] !== mouseAt[ 0 ] || at[ 1 ] !== mouseAt[ 1 ] )
			mouseHasMoved = true;
		return mouseHasMoved;
	}

	// --- Countdown ----------------------------------------------------------------------

	function Countdown( seconds, onTick, onDone )
	{
		var self = { left: seconds, running: false, serial: 0 };
		function tick( serial )
		{
			if ( !self.running || serial !== self.serial )
				return;
			if ( self.left <= 0 )
			{
				self.running = false;
				onDone();
				return;
			}
			onTick( self.left );
			self.left--;
			$.Schedule( 1, function () { tick( serial ); } );
		}
		self.start = function () { self.left = seconds; self.running = true; self.serial++; tick( self.serial ); };
		self.cancel = function () { self.running = false; self.serial++; };
		// a party member's X adds time instead (ODST "Press X to delay")
		self.delay = function ( s ) { if ( self.running ) self.left = Math.min( seconds, self.left + s ); };
		return self;
	}

	// --- stage: 1280 x 720 design space, letterboxed in narrower views ------------------

	var scaled = 0;
	function stage( el )
	{
		function fit()
		{
			var w = Bulwark.Width(), h = Bulwark.Height();
			var k = w > 0 && h > 0 ? Math.min( 1, w / 1280, h / 720 ) : 1;
			if ( Math.abs( k - scaled ) > 0.0001 )
			{
				scaled = k;
				el.style.transform = k < 1 ? "scale3d( " + k.toFixed( 4 ) + ", " + k.toFixed( 4 ) + ", 1 )" : "none";
			}
			$.Schedule( 0.5, fit );
		}
		fit();
	}

	// --- hooks: what a game hears ---------------------------------------------------------
	// Every choice is sent to the client game as CSQC_UIAction(view, "lobby", json)
	// (or Menu_UIAction from the menu progs). A game replaces these to drive its
	// own lobby; the template only logs them.

	var hooks = {
		send: function ( what, data )
		{
			var msg = { what: what };
			for ( var k in data || {} )
				msg[ k ] = data[ k ];
			Bulwark.Send( "lobby", JSON.stringify( msg ) );
		}
	};

	// --- the ODST roster nameplate (roster.skn3, 286 x 124), styled by odst.css ---------
	// p: { name, tag, color, talking } or null for an empty slot; join: show "(A) Join"

	function odstCard( parent, p, x, y, join )
	{
		var card = make( "Button", parent, "od-card" + ( p ? "" : " od-card-empty" ) + ( p && p.talking ? " talking" : "" ), { x: x, y: y, hit: true } );
		make( "Panel", card, "od-card-bg" );
		if ( p )
		{
			label( make( "Panel", card, "lk-ph od-card-model" ), "lk-ph-text", "MODEL" );
			make( "Panel", card, "od-card-fill" );
			label( card, "od-card-name", p.name );
			make( "Panel", card, "od-card-bar", { style: "background-color:" + p.color + ";" } );
			for ( var k = 0; k < 4; k++ )
				label( make( "Panel", card, "od-card-plate", { x: 88 + 31 * k } ), "", ( p.tag || "" ).charAt( k ) );
			label( make( "Panel", card, "lk-ph od-card-emblem" ), "lk-ph-text", "EMBLEM" );
			make( "Panel", card, "od-card-talk" );
		}
		else if ( join )
		{
			var j = make( "Panel", card, "od-card-join" );
			glyph( j, "A" );
			label( j, "", "Join" );
		}
		return card;
	}

	// --- a message band across the stage (STARTING GAME, notices); A or B closes it ----

	function band( stageEl, title, body, keys )
	{
		var el = make( "Panel", stageEl, "lk-band lk-out" );
		label( el, "lk-band-title", title );
		label( el, "lk-band-body lk-wrap", body );
		hints( make( "Panel", el, "lk-hints lk-band-hints" ), keys || [ [ "B", "Back" ] ] );
		var layer = { modal: true, id: "band", on: function ( a )
		{
			if ( a === "back" || a === "accept" )
			{
				pop( layer );
				el.AddClass( "lk-out" );
				el.DeleteAsync( 0.25 );
			}
			return true;
		} };
		push( layer );
		$.Schedule( 0, function () { el.RemoveClass( "lk-out" ); } );
	}

	// stagger helpers for the Halo-timed moves: a 333 ms hold then a 333 ms move
	var BEAT = 666;

	return {
		make: make, label: label, glyph: glyph, hints: hints, odstCard: odstCard, band: band,
		input: { push: push, pop: pop, top: top, act: act, lock: lock, layers: layers, log: log, filter: filter },
		skin: skin,
		mouseMoved: mouseMoved, List: List, Countdown: Countdown, stage: stage, hooks: hooks, BEAT: BEAT
	};
} )();
