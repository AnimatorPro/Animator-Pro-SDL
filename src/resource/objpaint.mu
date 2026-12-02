// Companion menu file of objpaint.poc, the OBJ painter.  The mode is named
// "objpaint": its menu bar is "Pull objpaint", its panel buttons
// "NameString objpaint_panel" and its messages "NameString objpaint_text".

// The menu bar.  The numbers are what mode_menu() is called with.  An item
// starting with a space can carry a check mark.
Pull objpaint
{
"Model",100
	{
	"Load Model...",101
	"Reload Textures",102
	"Export Textures...",103
	"Export Current...",104
	"Save Flic...",105
	"Quit",106
	}
"Edit",600
	{
	"Undo  Bksp",601
	"Redo  R",602
	}
"View",200
	{
	" 3D",202
	" 2D",203
	" Mixed",204
	"----",210
	" Wireframe",201
	" Isolate Part",205
	" Backfaces",206
	" Affine Mapping",207
	" Up Axis Y",208
	"View Colours...",209
	}
"Part",400
	{
	"Select...",401
	"Next  ]",402
	"Previous  [",403
	"Frame Part  f",404
	"Frame All  F",405
	}
"Paint",500
	{
	" Limit: Off",501
	" Limit: Part",502
	" Limit: Material",503
	" Limit: UV Island",504
	" Limit: Normal Cone",505
	" Limit: Plane",506
	"----",510
	" Connected Only",507
	"Glancing Cutoff...",508
	" Paint Backfaces",509
	" Texel-Size Brush",511
	"Seam Padding...",512
	}
"Texture",300
	{
	"Next",301
	"Previous",302
	" Alpha",303
	}
}

// The panel: its title and the buttons on row 2.
NameString objpaint_panel
{
title "OBJ Paint"
b1 "Prev"
b2 "Next"
b3 "*Wire"
b4 "*3D"
b5 "*2D"
b6 "*Mixed"
b7 "Part..."
b8 "*Isolate"
}

// Every message the script shows.  %s, %d are filled in by the script.
NameString objpaint_text
{
pick_model "Choose an OBJ model to paint"
open "Open"
load_failed "Could not load %s (error %d)."
no_uvs "%s has no UVs: there is nothing to paint on."
no_faces "%s has no faces."
warnings "Loading %s:"
no_textures "%s names no texture files. Paint on an image file, or on a blank texture?"
image_file "Image File"
blank "Blank Texture"
cancel "Cancel"
pick_image "Choose a texture image"
blank_size "Blank texture size, width x height (1 to 4096 each)"
blank_size_bad "Width x height, each a whole number from 1 to 4096, such as 256x256"
crop_head "A flic has one size, so these textures will be cropped to %dx%d, keeping their bottom left corner:"
crop_line "%s: %dx%d to %dx%d"
crop_tail "The cropped image becomes the whole texture. The model's UVs still span the whole texture, so on these textures they no longer land on the same parts of the image."
continue "Continue"
replace "Replace the current flic with the %d textures of %s (%dx%d)? What is in the flic now is lost."
import_failed "Could not read texture %s (error %d)."
no_model "No model: Model > Load Model to open one"
status "%s  texture %d of %d  %s"
status_part "%s  texture %d of %d  %s  part %s"
pick_part "Choose the part to work on"
all_parts "All"
list_group "%s"
list_material "%s (material)"
view_colours "Which colour?"
colour_grad_top "Background Top"
colour_grad_bottom "Background Bottom"
colour_wire "Wire"
colour_active_wire "Active Part Wire"
colour_dot "Vertex Dot"
colour_surround "2D Surround"
blank_name "blank"
export_to "Export the textures where?"
originals "Over the Originals"
folder "Into a Folder..."
pick_folder "Choose a name in the folder to export into"
save_here "Save Here"
export_head "These files will be written, replacing what is there, with no backup:"
cropped_note " (cropped from %dx%d)"
replaced_note " (replaces a file)"
export_failed "Export failed (error %d)."
exported "Exported %d textures."
reload "Reload the textures from their files? Everything painted since they were last exported is lost."
save_flic "Save the flic"
save "Save"
save_failed "Could not save %s (error %d)."
glancing "Paint faces seen at up to this many degrees from straight on (90: any angle)"
seam_padding "Texels a 3D stroke may paint past a UV edge, into texels no face uses"
switch_texture "That part is painted on texture %d, %s. Switch to it?"
ink_3d "Scrape reads the swap screen, which is the size of the texture, not of the 3D view, so it cannot paint here. Use it in the 2D view."
}
