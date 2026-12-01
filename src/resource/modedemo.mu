// Companion menu file of modedemo.poc, the script mode demo.  A script mode
// named "modedemo" takes its menu bar from "Pull modedemo", the labels of
// its panel buttons from "NameString modedemo_panel" and the strings it asks
// for with ModeString() from "NameString modedemo_text".

// The menu bar.  The numbers are what mode_menu() is called with.  An item
// that can carry a check mark starts with a space; ModeSetChecked() puts the
// asterisk there.  An item's key is its first letter after that space.
Pull modedemo
{
"Demo",100
	{
	" Checked",101
	" Disabled",102
	"Ask",103
	"Fail",104
	"Restart",105
	"Guarded",106
	"Quit",107
	}
"View",200
	{
	" Texture View",201
	" No View",202
	}
}

// The panel: a title, then buttons b1-b8 on row 2.  A label starting with
// '*' is a toggle; a button with no label is not shown.
NameString modedemo_panel
{
title "Mode Demo"
b1 "*Toggle"
b2 "Push"
}

NameString modedemo_text
{
hello "Try the Demo menu, buttons, X key"
ask "Pick a colour"
}
