// NTSC Battle Hub / Online Hub UI mockup controller (layout/web/battlehub-ntsc.xml).
// Renders crisp 1-bit pixel text at 512x384 (exact 0.8x of Figma 640x480) with
// 1/2px outside strokes and stroked-silhouette drop shadows, then sharp-bilinear
// blits via PROG_2D_SHARP to any window resolution.
var BattleHubUI = ( function ()
{
	var RING1 = [
		"ol-r1-tl", "ol-r1-t", "ol-r1-tr",
		"ol-r1-l",             "ol-r1-r",
		"ol-r1-bl", "ol-r1-b", "ol-r1-br"
	];

	var RING2 = [
		"ol-r2-tl", "ol-r2-t", "ol-r2-tr",
		"ol-r2-l",             "ol-r2-r",
		"ol-r2-bl", "ol-r2-b", "ol-r2-br"
	];

	// Stroked-silhouette drop shadow taps: cast the outer bottom/right stroke profile
	// shifted by (1,1) for 8px text (1px stroke) and (2,2) for 16px text (2px stroke).
	var SHADOW_CHAT = [ "ol-sh-chat" ];
	var SHADOW1 = [ "ol-sh1-b", "ol-sh1-r", "ol-sh1-br" ];
	var SHADOW2 = [ "ol-sh2-b", "ol-sh2-bl", "ol-sh2-r", "ol-sh2-tr", "ol-sh2-br" ];

	// Linear top-to-bottom luminance fade matching Figma Group 21 (Rectangle 13 mask: 0 -> 0.85)
	var CHAT_MOCK = [
		{ op: 0.08, text: "player: hi" },
		{ op: 0.18, text: "player2: hi yourself asshole" },
		{ op: 0.30, text: "player: WHOOOOA lets kill this guy lets killl this guy" },
		{ op: 0.42, text: "with hammers" },
		{ op: 0.54, text: "player2: idk why youre freaking out" },
		{ op: 0.66, text: "player: bro you just came at me for no REASON bro" },
		{ op: 0.74, text: "player2: it was a figure of speech" },
		{ op: 0.80, text: "player: uh huh" },
		{ op: 0.84, text: "player2: yeah" },
		{ op: 0.86, text: "player3: dose anyone want to play touys with me." }
	];

	var showSafe = false;
	var showBackdrop = false;

	function populateText( host, text, ringList, shadowList )
	{
		if ( !host )
			return;
		var wrap = $.CreatePanel( "Panel", host, "" );
		wrap.AddClass( "ol-wrap" );
		wrap.hittest = false;
		if ( shadowList )
		{
			for ( var s = 0; s < shadowList.length; s++ )
			{
				var sh = $.CreatePanel( "Label", wrap, "" );
				sh.AddClass( "ol-sh" );
				sh.AddClass( shadowList[ s ] );
				sh.text = text;
				sh.hittest = false;
			}
		}
		if ( ringList )
		{
			for ( var r = 0; r < ringList.length; r++ )
			{
				var bg = $.CreatePanel( "Label", wrap, "" );
				bg.AddClass( ringList[ r ] );
				bg.text = text;
				bg.hittest = false;
			}
		}
		var fg = $.CreatePanel( "Label", wrap, "" );
		fg.AddClass( "txt-fg" );
		fg.text = text;
		fg.hittest = false;
	}

	function buildMockup()
	{
		// Top-right Lobby pill lines (Figma 207:382: standard 07_55 + standard 07_57, 1px outline + (1,1) drop shadow)
		var lobbyHost = $( "#LobbyText" );
		if ( lobbyHost )
		{
			var l0 = $.CreatePanel( "Panel", lobbyHost, "" );
			l0.AddClass( "lobby-line" );
			l0.AddClass( "lobby-line-0" );
			l0.hittest = false;
			populateText( l0, "Lobby:", RING1, SHADOW1 );

			var l1 = $.CreatePanel( "Panel", lobbyHost, "" );
			l1.AddClass( "lobby-line" );
			l1.AddClass( "lobby-line-1" );
			l1.hittest = false;
			populateText( l1, "North America West", RING1, SHADOW1 );
		}

		// Top-right Clock (2px outline + (2,2) drop shadow)
		populateText( $( "#HubClock" ), "02:30pm", RING2, SHADOW2 );

		// Bottom-left Chat feed (NO stroke — strokes.visible=False in Figma — only (1,1) drop shadow + linear fade)
		var chatHost = $( "#ChatLines" );
		if ( chatHost )
		{
			for ( var i = 0; i < CHAT_MOCK.length; i++ )
			{
				var row = $.CreatePanel( "Panel", chatHost, "" );
				row.AddClass( "chat-line" );
				row.style.opacity = CHAT_MOCK[ i ].op;
				row.hittest = false;
				populateText( row, CHAT_MOCK[ i ].text, null, SHADOW_CHAT );
			}
		}

		// Bottom-left Dock button labels (1px outline + (1,1) drop shadow)
		populateText( $( "#DockLbl0" ), "Duel Seats", RING1, SHADOW1 );
		populateText( $( "#DockLbl1" ), "Chat", RING1, SHADOW1 );
		populateText( $( "#DockLbl2" ), "Matchmaking", RING1, SHADOW1 );

		// Bottom-right Quick Play widget
		populateText( $( "#QuickPlayHeader" ), "QUICK PLAY", RING2, SHADOW2 );
		populateText( $( "#QuickPlayTimer" ), "00:32", RING1, null );
		populateText( $( "#QuickPlayStatus" ), "Currently searching for Duel Matches...", RING1, SHADOW1 );
	}

	function toggleSafe()
	{
		showSafe = !showSafe;
		var p = $( "#SafeArea" );
		if ( p ) p.SetHasClass( "hidden", !showSafe );
	}

	function toggleBackdrop()
	{
		showBackdrop = !showBackdrop;
		var p = $( "#NtscStage" );
		if ( p ) p.SetHasClass( "show-backdrop", showBackdrop );
	}

	function click( idx )
	{
		// Mockup only; no gameplay action required.
	}

	$.RegisterForUnhandledEvent( "toggle_safe", toggleSafe );
	$.RegisterForUnhandledEvent( "toggle_backdrop", toggleBackdrop );

	buildMockup();

	return {
		Click: click,
		ToggleSafe: toggleSafe,
		ToggleBackdrop: toggleBackdrop
	};
} )();
