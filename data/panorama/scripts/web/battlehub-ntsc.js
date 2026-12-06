// NTSC Battle Hub UI test controller (layout/web/battlehub-ntsc.xml).
// Builds the 2px-outlined font scaling test lines and wires the 3 dock buttons:
//   Button 0: toggle NTSC Safe Area bounds overlay
//   Button 1: toggle 16px (2x) vs 8px (1x) font size preview
//   Button 2: toggle translucent Figma canvas backdrop
var BattleHubUI = ( function ()
{
	var RINGS = [
		"ring-tl", "ring-t", "ring-tr",
		"ring-l",            "ring-r",
		"ring-bl", "ring-b", "ring-br"
	];

	var LINES = [
		{ cls: "font-55", text: "font scaling test" },
		{ cls: "font-55", text: "FONT SCALING TEST" },
		{ cls: "font-57", text: "font scaling test" },
		{ cls: "font-57", text: "FONT SCALING TEST" }
	];

	var showSafe = false;
	var smallFont = false;
	var showBackdrop = false;

	function buildOutlinedLines()
	{
		var host = $( "#FontTestText" );
		if ( !host )
			return;
		for ( var i = 0; i < LINES.length; i++ )
		{
			var row = $.CreatePanel( "Panel", host, "FontLine" + i );
			row.AddClass( "outline-line" );
			row.AddClass( LINES[ i ].cls );
			row.hittest = false;
			for ( var r = 0; r < RINGS.length; r++ )
			{
				var bg = $.CreatePanel( "Label", row, "" );
				bg.AddClass( RINGS[ r ] );
				bg.text = LINES[ i ].text;
				bg.hittest = false;
			}
			var fg = $.CreatePanel( "Label", row, "" );
			fg.AddClass( "txt-fg" );
			fg.text = LINES[ i ].text;
			fg.hittest = false;
		}
	}

	function toggleSafe()
	{
		showSafe = !showSafe;
		var p = $( "#SafeArea" );
		if ( p ) p.SetHasClass( "hidden", !showSafe );
		var b = $( "#DockBtn0" );
		if ( b ) b.SetHasClass( "is-active", showSafe );
	}

	function toggleFontScale()
	{
		smallFont = !smallFont;
		var p = $( "#FontTestText" );
		if ( p ) p.SetHasClass( "size-small", smallFont );
		var b = $( "#DockBtn1" );
		if ( b ) b.SetHasClass( "is-active", smallFont );
	}

	function toggleBackdrop()
	{
		showBackdrop = !showBackdrop;
		var p = $( "#NtscStage" );
		if ( p ) p.SetHasClass( "show-backdrop", showBackdrop );
		var b = $( "#DockBtn2" );
		if ( b ) b.SetHasClass( "is-active", showBackdrop );
	}

	function click( idx )
	{
		if ( idx === 0 ) toggleSafe();
		else if ( idx === 1 ) toggleFontScale();
		else if ( idx === 2 ) toggleBackdrop();
	}

	$.RegisterForUnhandledEvent( "toggle_safe", toggleSafe );
	$.RegisterForUnhandledEvent( "toggle_font", toggleFontScale );
	$.RegisterForUnhandledEvent( "toggle_backdrop", toggleBackdrop );

	buildOutlinedLines();

	return {
		Click: click,
		ToggleSafe: toggleSafe,
		ToggleFontScale: toggleFontScale,
		ToggleBackdrop: toggleBackdrop
	};
} )();
