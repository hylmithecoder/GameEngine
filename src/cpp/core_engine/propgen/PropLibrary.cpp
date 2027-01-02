// The prop types: parameter schemas and the builders that assemble the parts.
// Metres, front = +Z, standing on y = 0.
#include "PropInternal.hpp"

namespace ilmeee::envgen::detail {
namespace {
using json = nlohmann::json;
using Face = Assembly::Face;

// ---- Schemas ----------------------------------------------------------------

PropParamDef Num(const char *key, const char *label, const char *group, float def, float lo, float hi, float vary, const char *help = "") {
  return {key, label, group, "float", def, lo, hi, vary, {}, help};
}
PropParamDef Int(const char *key, const char *label, const char *group, int def, int lo, int hi, float vary, const char *help = "") {
  return {key, label, group, "int", def, (float)lo, (float)hi, vary, {}, help};
}
PropParamDef Flag(const char *key, const char *label, const char *group, bool def, float vary = 0.0f, const char *help = "") {
  return {key, label, group, "bool", def, 0, 1, vary, {}, help};
}
PropParamDef Pick(const char *key, const char *label, const char *group, std::vector<std::string> options, float vary = 0.0f, const char *help = "") {
  PropParamDef d{key, label, group, "enum", options[0], 0, 1, vary, options, help};
  return d;
}
PropParamDef Color(const char *key, const char *label, const char *def, float vary, const char *help = "") {
  return {key, label, "Look", "color", def, 0, 1, vary, {}, help};
}
PropParamDef Text(const char *key, const char *label, const char *def, const char *help = "") {
  return {key, label, "Contents", "text", def, 0, 1, 0, {}, help};
}
PropParamDef Stains(float def = 0.5f) {
  return Num("stains", "Stains", "Look", def, 0, 1, 0.5f, "Stains, drips and cracks on top of the general wear; grows with wear");
}
PropParamDef WoodPick() { return Pick("material", "Material", "Look", {"wood", "painted_wood", "plastic"}); }

std::vector<PropTypeInfo> MakeTypes() {
  std::vector<PropTypeInfo> t;
  t.push_back({"toilet", "Toilet", "bathroom", "Flush toilet: lathe-turned bowl, seat, lid, tank, button or lever, water pipe. Or a squat toilet.", {
      Pick("style", "Style", "Shape", {"sitting", "squat"}),
      Num("width", "Bowl width", "Size", 0.37f, 0.30f, 0.50f, 0.05f), Num("depth", "Depth", "Size", 0.69f, 0.55f, 0.85f, 0.05f),
      Num("rim_height", "Rim height", "Size", 0.40f, 0.30f, 0.50f, 0.05f),
      Num("tank_width", "Tank width", "Size", 0.40f, 0.30f, 0.55f, 0.08f), Num("tank_height", "Tank height", "Size", 0.36f, 0.25f, 0.50f, 0.08f),
      Num("squareness", "Squareness", "Shape", 0.25f, 0, 1, 0.8f, "0 = oval bowl, 1 = boxy modern bowl"),
      Flag("seat", "Seat", "Shape", true), Pick("lid", "Lid", "Shape", {"open", "closed", "missing"}, 0.35f),
      Pick("flush", "Flush", "Shape", {"button", "lever"}, 1.0f), Flag("pipe", "Water pipe", "Shape", true),
      Color("color", "Ceramic", "#E8E7E0", 0.03f), Color("seat_color", "Seat", "#DEDDD5", 0.05f),
      Num("limescale", "Bowl stains", "Look", 0.5f, 0, 1, 0.6f, "Brown streaks inside the bowl, scaled by wear"), Stains()}});
  t.push_back({"sink", "Sink", "bathroom", "Washbasin with faucet, drain and trap or pedestal.", {
      Pick("style", "Style", "Shape", {"pedestal", "wall"}, 1.0f), Num("width", "Width", "Size", 0.52f, 0.35f, 0.90f, 0.08f),
      Num("depth", "Depth", "Size", 0.43f, 0.30f, 0.60f, 0.06f), Num("height", "Height", "Size", 0.84f, 0.60f, 1.0f, 0.03f),
      Num("squareness", "Squareness", "Shape", 0.4f, 0, 1, 0.7f), Pick("faucet", "Faucet", "Shape", {"single", "two_taps"}, 1.0f),
      Color("color", "Ceramic", "#E9E8E2", 0.03f), Stains()}});
  t.push_back({"bookshelf", "Bookshelf", "books", "Bookcase filled with individually sized books that stand, lean or lie.", {
      Num("width", "Width", "Size", 1.0f, 0.4f, 2.4f, 0.10f), Num("height", "Height", "Size", 1.9f, 0.6f, 2.8f, 0.07f), Num("depth", "Depth", "Size", 0.29f, 0.2f, 0.5f, 0.06f),
      Int("levels", "Shelves", "Shape", 5, 1, 8, 0.0f), Num("fill", "Books", "Contents", 0.82f, 0, 1, 0.14f, "How much of the shelves holds books"),
      Num("tidiness", "Tidiness", "Contents", 0.65f, 0, 1, 0.3f, "1 = upright rows, 0 = leaning, lying and sticking out"),
      Num("sag", "Shelf sag", "Shape", 0.3f, 0, 1, 0.5f, "Shelves bend under the books"),
      Pick("palette", "Book colours", "Contents", {"mixed", "textbook", "antique", "pastel"}, 0.0f),
      Text("titles", "Titles", "", "Book titles separated by ;  Empty = built-in list"),
      Flag("decor", "Decorations", "Contents", true, 0.4f, "A vase, cup or box between the books"),
      Flag("cabinet_base", "Cupboard below", "Shape", false, 0.35f), Flag("back_panel", "Back panel", "Shape", true), Flag("crown", "Crown moulding", "Shape", true, 0.5f),
      Pick("material", "Material", "Look", {"wood", "painted_wood", "metal"}), Color("color", "Frame", "#7A5233", 0.10f), Stains(0.4f)}});
  t.push_back({"book", "Book", "books", "One book with cover boards, recessed page block and a title.", {
      Pick("state", "State", "Shape", {"lying", "standing", "open"}), Num("height", "Height", "Size", 0.22f, 0.08f, 0.45f, 0.14f), Num("width", "Width", "Size", 0.155f, 0.06f, 0.35f, 0.12f),
      Num("thickness", "Thickness", "Size", 0.028f, 0.005f, 0.10f, 0.40f), Flag("hardcover", "Hard cover", "Shape", true, 0.4f),
      Text("title", "Title", "", "Empty = picked by the seed"), Text("author", "Author", ""),
      Flag("bookmark", "Bookmark", "Contents", true, 0.6f), Color("color", "Cover", "#7D2B27", 0.45f), Color("page_color", "Paper", "#E4DAC0", 0.04f), Stains(0.4f)}});
  t.push_back({"book_stack", "Book stack", "books", "Pile of different books, slightly turned against each other.", {
      Int("count", "Books", "Contents", 6, 1, 24, 0.35f), Num("book_size", "Book height", "Size", 0.23f, 0.12f, 0.40f, 0.08f),
      Num("tidiness", "Tidiness", "Contents", 0.5f, 0, 1, 0.5f), Pick("palette", "Book colours", "Contents", {"mixed", "textbook", "antique", "pastel"}),
      Text("titles", "Titles", "", "Book titles separated by ;"), Color("color", "Page colour", "#E4DAC0", 0.04f), Stains(0.3f)}});
  t.push_back({"wardrobe", "Wardrobe", "furniture", "Cupboard with panelled hinged doors, drawers, handles and feet.", {
      Num("width", "Width", "Size", 1.15f, 0.5f, 2.4f, 0.10f), Num("height", "Height", "Size", 2.0f, 1.2f, 2.6f, 0.06f), Num("depth", "Depth", "Size", 0.56f, 0.35f, 0.8f, 0.06f),
      Int("doors", "Doors", "Shape", 2, 1, 4, 0.0f), Int("drawers", "Drawers", "Shape", 1, 0, 3, 0.9f),
      Pick("door_style", "Door style", "Shape", {"panel", "flat", "louver"}, 1.0f), Num("open", "Open", "Shape", 0.0f, 0, 1, 0, "Opening angle of the doors"),
      Pick("handle", "Handles", "Shape", {"knob", "bar"}, 1.0f), Flag("crown", "Crown moulding", "Shape", true, 0.5f), Flag("mirror", "Mirror", "Shape", false, 0.3f),
      Pick("material", "Material", "Look", {"wood", "painted_wood"}), Color("color", "Colour", "#6E4A2E", 0.12f), Color("handle_color", "Handle colour", "#8A7A55", 0.08f), Stains(0.4f)}});
  t.push_back({"cabinet", "Locker", "furniture", "Sheet-metal locker with vents, latches and number plates.", {
      Num("width", "Width", "Size", 0.80f, 0.3f, 2.4f, 0.0f), Num("height", "Height", "Size", 1.85f, 0.6f, 2.4f, 0.03f), Num("depth", "Depth", "Size", 0.48f, 0.3f, 0.8f, 0.05f),
      Int("doors", "Columns", "Shape", 2, 1, 6, 0.0f), Int("tiers", "Rows", "Shape", 1, 1, 4, 0.5f), Int("open_doors", "Open doors", "Shape", 0, 0, 6, 0.0f),
      Flag("vents", "Vents", "Shape", true), Flag("numbers", "Number plates", "Contents", true), Int("stickers", "Stickers", "Contents", 1, 0, 8, 1.0f),
      Pick("material", "Material", "Look", {"painted_metal", "metal", "painted_wood"}), Color("color", "Paint", "#6F8490", 0.12f), Stains()}});
  t.push_back({"table", "Table", "furniture", "Table with plank top, apron and shaped legs.", {
      Num("width", "Width", "Size", 1.40f, 0.4f, 3.0f, 0.08f), Num("depth", "Depth", "Size", 0.80f, 0.3f, 1.6f, 0.06f), Num("height", "Height", "Size", 0.76f, 0.3f, 1.2f, 0.02f),
      Pick("top", "Top", "Shape", {"rectangular", "round"}), Num("top_thickness", "Top thickness", "Shape", 0.035f, 0.01f, 0.1f, 0.25f), Int("planks", "Planks", "Shape", 5, 1, 10, 0.4f),
      Pick("legs", "Legs", "Shape", {"square", "tapered", "turned", "metal"}, 1.0f), Num("leg_thickness", "Leg thickness", "Shape", 0.065f, 0.025f, 0.15f, 0.15f),
      Flag("drawer", "Drawer", "Shape", false, 0.35f), Flag("stretcher", "Stretchers", "Shape", false, 0.4f),
      WoodPick(), Color("color", "Top", "#80562F", 0.12f), Color("leg_color", "Legs", "#6B472A", 0.10f), Stains()}});
  t.push_back({"chair", "Chair", "furniture", "Chair with shaped seat, curved back and optional cushion.", {
      Num("width", "Width", "Size", 0.45f, 0.3f, 0.7f, 0.05f), Num("depth", "Depth", "Size", 0.44f, 0.3f, 0.7f, 0.05f), Num("seat_height", "Seat height", "Size", 0.46f, 0.25f, 0.8f, 0.03f),
      Num("back_height", "Back height", "Size", 0.46f, 0.0f, 0.9f, 0.08f), Pick("back", "Back", "Shape", {"slats", "bars", "panel"}, 1.0f),
      Pick("legs", "Legs", "Shape", {"square", "tapered", "turned", "metal"}, 1.0f), Num("recline", "Recline", "Shape", 7.0f, 0, 20, 0.3f, "Backward angle of the back, degrees"),
      Flag("cushion", "Cushion", "Shape", false, 0.3f), WoodPick(), Color("color", "Colour", "#7C532E", 0.12f), Color("cushion_color", "Cushion", "#7A3B35", 0.25f), Stains(0.4f)}});
  t.push_back({"school_desk", "School desk", "furniture", "Classroom desk with tube or wooden frame, book tray, chair and scribbles.", {
      Num("width", "Width", "Size", 0.70f, 0.5f, 1.6f, 0.04f), Num("depth", "Depth", "Size", 0.48f, 0.35f, 0.8f, 0.04f), Num("height", "Height", "Size", 0.74f, 0.5f, 0.9f, 0.02f),
      Pick("frame", "Frame", "Shape", {"metal", "wood"}), Flag("tray", "Book tray", "Shape", true), Flag("chair", "Chair", "Contents", true),
      Num("chair_offset", "Chair offset", "Contents", 0.25f, 0, 1, 0.9f, "How far the chair is pushed out and turned"),
      Int("graffiti", "Scribbles", "Contents", 2, 0, 10, 1.0f), Color("color", "Wood", "#A9794A", 0.10f), Color("frame_color", "Frame colour", "#3E4A52", 0.12f), Stains()}});
  t.push_back({"bed", "Bed", "furniture", "Bed with frame, mattress, pillow and blanket.", {
      Num("width", "Width", "Size", 0.95f, 0.7f, 2.0f, 0.04f), Num("length", "Length", "Size", 2.0f, 1.2f, 2.3f, 0.02f), Num("height", "Mattress height", "Size", 0.50f, 0.25f, 0.8f, 0.06f),
      Pick("frame", "Frame", "Shape", {"metal", "wood"}), Num("headboard", "Headboard height", "Shape", 0.50f, 0.0f, 1.0f, 0.12f), Int("pillows", "Pillows", "Contents", 1, 0, 2, 0.0f),
      Flag("blanket", "Blanket", "Contents", true), Num("messy", "Messiness", "Contents", 0.4f, 0, 1, 0.7f),
      Color("color", "Frame", "#5A625F", 0.12f), Color("sheet_color", "Sheet", "#C9C4B5", 0.06f), Color("blanket_color", "Blanket", "#5C6B62", 0.20f), Stains()}});
  t.push_back({"vase", "Vase", "decor", "Lathe-turned vase, with flowers if wanted.", {
      Pick("shape", "Shape", "Shape", {"classic", "bottle", "bowl", "urn"}, 1.0f), Num("height", "Height", "Size", 0.28f, 0.08f, 1.2f, 0.18f), Num("radius", "Radius", "Size", 0.085f, 0.03f, 0.5f, 0.15f),
      Int("flowers", "Flowers", "Contents", 0, 0, 14, 0.0f), Flag("withered", "Withered", "Contents", false), Flag("bands", "Painted bands", "Look", true, 0.5f),
      Color("color", "Glaze", "#4F7C86", 0.35f), Color("flower_color", "Flowers", "#C8485A", 0.30f), Stains(0.3f)}});
  t.push_back({"cup", "Cup", "decor", "Mug, tumbler or bowl.", {
      Pick("style", "Style", "Shape", {"mug", "tumbler", "bowl"}), Num("height", "Height", "Size", 0.095f, 0.04f, 0.25f, 0.10f), Num("radius", "Radius", "Size", 0.041f, 0.02f, 0.15f, 0.10f),
      Flag("liquid", "Filled", "Contents", false, 0.3f), Pick("material", "Material", "Look", {"ceramic", "plastic", "metal"}), Color("color", "Colour", "#D7D2C4", 0.20f), Color("liquid_color", "Drink", "#3B2314", 0.05f), Stains(0.4f)}});
  t.push_back({"trash_bin", "Trash bin", "decor", "Bin with rim, lid and crumpled paper.", {
      Pick("style", "Style", "Shape", {"round", "square"}, 1.0f), Num("height", "Height", "Size", 0.55f, 0.2f, 1.2f, 0.08f), Num("radius", "Radius", "Size", 0.19f, 0.08f, 0.5f, 0.06f),
      Pick("lid", "Lid", "Shape", {"missing", "closed", "leaning"}, 0.6f), Num("fill", "Trash", "Contents", 0.6f, 0, 1, 0.5f), Text("label", "Label", "SAMPAH"),
      Pick("material", "Material", "Look", {"plastic", "painted_metal", "metal"}), Color("color", "Colour", "#3F6B4F", 0.15f), Stains()}});
  t.push_back({"crate", "Crate", "furniture", "Nailed wooden crate of single planks.", {
      Num("width", "Width", "Size", 0.88f, 0.2f, 2.0f, 0.05f), Num("height", "Height", "Size", 0.84f, 0.2f, 2.0f, 0.05f), Num("depth", "Depth", "Size", 0.88f, 0.2f, 2.0f, 0.05f),
      Int("planks", "Planks per side", "Shape", 5, 2, 10, 0.25f), Flag("diagonal", "Diagonal brace", "Shape", false, 0.5f), Pick("lid", "Lid", "Shape", {"closed", "leaning", "missing"}),
      Text("label", "Stencil", "", "Painted on the front, e.g. FRAGILE"), Pick("material", "Material", "Look", {"wood", "painted_wood"}), Color("color", "Wood", "#93693C", 0.12f), Stains(0.4f)}});
  t.push_back({"barrel", "Barrel", "furniture", "Coopered barrel with staves and hoops, or a steel drum.", {
      Pick("style", "Style", "Shape", {"wood", "drum"}), Num("height", "Height", "Size", 0.92f, 0.3f, 1.6f, 0.05f), Num("radius", "Radius", "Size", 0.31f, 0.12f, 0.8f, 0.05f),
      Num("bulge", "Bulge", "Shape", 0.14f, 0, 0.35f, 0.25f), Int("staves", "Staves", "Shape", 16, 8, 30, 0.15f), Int("hoops", "Hoops", "Shape", 4, 2, 6, 0.3f),
      Flag("open_top", "Open top", "Shape", false, 0.0f), Text("label", "Label", ""), Color("color", "Colour", "#7B552F", 0.12f), Color("hoop_color", "Hoops", "#5B5B5C", 0.06f), Stains()}});
  t.push_back({"shelf", "Storage shelf", "furniture", "Open storage rack with boxes, jars and cans.", {
      Num("width", "Width", "Size", 1.5f, 0.5f, 3.0f, 0.06f), Num("height", "Height", "Size", 2.0f, 0.6f, 3.0f, 0.04f), Num("depth", "Depth", "Size", 0.42f, 0.2f, 0.9f, 0.06f),
      Int("levels", "Shelves", "Shape", 5, 2, 8, 0.0f), Pick("style", "Style", "Shape", {"wood", "metal"}), Num("clutter", "Contents", "Contents", 0.45f, 0, 1, 0.5f), Num("tidiness", "Tidiness", "Contents", 0.5f, 0, 1, 0.4f),
      Color("color", "Colour", "#80583A", 0.12f), Stains(0.4f)}});
  t.push_back({"door", "Door", "structure", "Door with casing, panels, hinges, handle and sign.", {
      Num("width", "Leaf width", "Size", 0.92f, 0.5f, 1.6f, 0.0f), Num("height", "Leaf height", "Size", 2.14f, 1.5f, 3.0f, 0.0f), Num("thickness", "Thickness", "Size", 0.042f, 0.02f, 0.1f, 0.0f),
      Pick("style", "Style", "Shape", {"panel", "flat", "planks", "glazed"}, 1.0f), Num("open", "Open", "Shape", 0, 0, 120, 0, "Opening angle in degrees"), Flag("frame", "Casing", "Shape", true),
      Pick("handle", "Handle", "Shape", {"lever", "knob"}, 1.0f), Text("sign", "Sign", "", "Plate on the door, e.g. KELAS 7A"),
      Pick("material", "Material", "Look", {"painted_wood", "wood", "painted_metal"}), Color("color", "Leaf", "#7E8C84", 0.15f), Color("frame_color", "Casing", "#C9C3B3", 0.08f), Stains()}});
  t.push_back({"bench", "Bench", "outdoor", "Bench with slats on stone, iron or wooden legs.", {
      Num("width", "Width", "Size", 1.70f, 0.6f, 3.0f, 0.06f), Num("depth", "Depth", "Size", 0.46f, 0.25f, 0.8f, 0.05f), Num("height", "Seat height", "Size", 0.45f, 0.25f, 0.6f, 0.03f),
      Pick("legs", "Legs", "Shape", {"stone", "iron", "wood"}), Int("slats", "Seat slats", "Shape", 4, 1, 8, 0.3f), Flag("back", "Backrest", "Shape", true), Color("color", "Wood", "#7D5835", 0.12f), Color("leg_color", "Legs", "#77776F", 0.06f), Stains()}});
  t.push_back({"lamp_post", "Lamp post", "outdoor", "Street lamp with cast base, curved arm and lantern.", {
      Num("height", "Height", "Size", 3.55f, 1.8f, 7.0f, 0.03f), Pick("style", "Style", "Shape", {"arm", "double", "top"}), Num("arm", "Arm length", "Size", 0.60f, 0.2f, 1.6f, 0.06f),
      Flag("lit", "Lit glass", "Look", true), Num("lean", "Lean", "Shape", 0.8f, 0, 12, 0.8f, "Degrees out of plumb"), Color("color", "Paint", "#2F3B38", 0.10f), Color("light_color", "Glass", "#FFDFA0", 0.03f), Stains(0.3f)}});
  t.push_back({"pillar", "Pillar", "structure", "Column with moulded base, capital and optional flutes.", {
      Num("height", "Height", "Size", 3.4f, 1.0f, 8.0f, 0.0f), Num("radius", "Radius", "Size", 0.23f, 0.08f, 0.8f, 0.04f), Pick("style", "Style", "Shape", {"round", "square"}), Flag("flutes", "Flutes", "Shape", true, 0.5f),
      Pick("material", "Material", "Look", {"stone", "concrete", "plaster", "painted_wood"}), Color("color", "Colour", "#8B8A84", 0.06f), Num("moss", "Moss", "Look", 0.0f, 0, 1, 0), Stains()}});
  t.push_back({"stairs", "Stairs", "structure", "Straight flight with nosed treads and handrails.", {
      Int("steps", "Steps", "Shape", 12, 2, 30, 0), Num("width", "Width", "Size", 1.6f, 0.6f, 5.0f, 0), Num("rise", "Height", "Size", 3.0f, 0.3f, 8.0f, 0), Num("run", "Length", "Size", 3.6f, 0.4f, 12.0f, 0),
      Pick("rail", "Handrail", "Shape", {"metal", "wood", "none"}), Pick("material", "Body", "Look", {"concrete", "stone", "plaster", "painted_wood"}), Color("color", "Body colour", "#87867F", 0.05f), Color("tread_color", "Treads", "#77756D", 0.06f), Stains()}});
  t.push_back({"fence", "Fence", "outdoor", "Fence section of single boards or iron bars.", {
      Num("width", "Width", "Size", 2.6f, 0.6f, 6.0f, 0), Num("height", "Height", "Size", 1.3f, 0.4f, 3.0f, 0.03f), Pick("style", "Style", "Shape", {"picket", "boards", "iron"}), Int("boards", "Boards", "Shape", 13, 3, 40, 0),
      Pick("tips", "Tips", "Shape", {"pointed", "rounded", "flat"}, 1.0f), Num("broken", "Missing boards", "Shape", 0.08f, 0, 0.8f, 0.9f), Pick("material", "Material", "Look", {"wood", "painted_wood"}), Color("color", "Colour", "#85684A", 0.10f), Stains(0.3f)}});
  t.push_back({"tombstone", "Tombstone", "outdoor", "Gravestone with carved name.", {
      Pick("style", "Style", "Shape", {"rounded", "pointed", "cross", "flat"}, 1.0f), Num("width", "Width", "Size", 0.60f, 0.3f, 1.2f, 0.08f), Num("height", "Height", "Size", 1.05f, 0.3f, 2.0f, 0.10f), Num("thickness", "Thickness", "Size", 0.15f, 0.06f, 0.4f, 0.12f),
      Num("lean", "Lean", "Shape", 3.0f, 0, 20, 0.9f, "Degrees it has sunk sideways"), Text("name", "Name", "R.I.P."), Text("dates", "Dates", ""), Color("color", "Stone", "#7F817C", 0.07f), Num("moss", "Moss", "Look", 0.35f, 0, 1, 0.6f), Stains()}});
  t.push_back({"archway", "Archway", "structure", "Gate of bevelled blocks with a real arch.", {
      Num("width", "Opening", "Size", 1.9f, 0.8f, 5.0f, 0), Num("height", "Opening height", "Size", 2.5f, 1.6f, 6.0f, 0), Num("depth", "Depth", "Size", 0.70f, 0.2f, 2.0f, 0), Num("pier", "Pier width", "Size", 0.45f, 0.2f, 1.2f, 0),
      Pick("style", "Arch", "Shape", {"round", "pointed", "flat"}), Num("irregular", "Irregularity", "Shape", 0.4f, 0, 1, 0.3f), Color("color", "Stone", "#84837C", 0.06f), Num("moss", "Moss", "Look", 0.2f, 0, 1, 0.5f), Stains(0.3f)}});
  t.push_back({"tree", "Tree", "outdoor", "Tree with curved trunk, branches and leaf clusters; pine or bare too.", {
      Pick("style", "Style", "Shape", {"leafy", "pine", "bare"}), Num("height", "Trunk height", "Size", 3.4f, 1.0f, 9.0f, 0.18f), Num("trunk", "Trunk radius", "Size", 0.20f, 0.05f, 0.8f, 0.18f), Num("crown", "Crown radius", "Size", 1.7f, 0.4f, 5.0f, 0.15f),
      Int("branches", "Branches", "Shape", 7, 2, 16, 0.25f), Num("crooked", "Crookedness", "Shape", 0.4f, 0, 1, 0.5f), Color("color", "Leaves", "#39552A", 0.12f), Color("bark_color", "Bark", "#4D3C2C", 0.08f), Num("moss", "Moss", "Look", 0.15f, 0, 1, 0.5f)}});
  t.push_back({"rock", "Rock", "outdoor", "Boulder with layered noise shape.", {
      Num("width", "Width", "Size", 1.5f, 0.15f, 6.0f, 0.22f), Num("height", "Height", "Size", 0.9f, 0.1f, 5.0f, 0.25f), Num("depth", "Depth", "Size", 1.3f, 0.15f, 6.0f, 0.22f), Num("rough", "Roughness", "Shape", 0.45f, 0, 1, 0.3f), Int("pebbles", "Pebbles", "Contents", 3, 0, 12, 0.8f),
      Color("color", "Stone", "#74746F", 0.07f), Num("moss", "Moss", "Look", 0.3f, 0, 1, 0.7f)}});
  return t;
}

// ---- Shared pieces ----------------------------------------------------------

struct Build {
  Assembly &a;
  Params p;
  Random rng;
  float wear;
  uint32_t seed;
};

Surface S(Mat mat, const vec3 &color, float roughness = 1.0f, int grain = 0, float density = 1.0f) {
  Surface s;
  s.mat = mat;
  s.color = color;
  s.roughness = roughness;
  s.grain = grain;
  s.density = density;
  return s;
}
// Every plank is its own piece of wood.
Surface Vary(Surface s, Random &rng, float amount = 0.08f) {
  s.color = ShiftColor(s.color, rng.Signed(amount * 0.08f), rng.Signed(amount), rng.Signed(amount * 1.6f));
  s.seed = rng.Next() | 1u;
  return s;
}
Mat MatOf(const std::string &name) {
  Mat m = Mat::Wood;
  ParseMaterial(name, m);
  return m;
}
float Lum(const vec3 &c) { return glm::dot(c, vec3(0.299f, 0.587f, 0.114f)); }

struct With { // scoped transform
  Assembly &a;
  mat4 keep;
  With(Assembly &as, const mat4 &m) : a(as), keep(as.xform) { a.xform = a.xform * m; }
  ~With() { a.xform = keep; }
};
mat4 Move(const vec3 &v) { return glm::translate(mat4(1.0f), v); }
mat4 Turn(float degrees, const vec3 &axis) { return glm::rotate(mat4(1.0f), glm::radians(degrees), axis); }
const vec3 X{1, 0, 0}, Y{0, 1, 0}, Z{0, 0, 1};

using Spot = std::pair<const char *, const char *>; // part, face
void Mark(Build &b, const std::vector<Spot> &spots, float scale, const char *const *types, int typeCount, float amount) {
  const int count = (int)std::lround(amount * b.wear * 9.0f * b.rng.Range(0.7f, 1.3f));
  for (int i = 0; i < count; ++i) {
    const Spot &s = spots[(size_t)b.rng.Int(0, (int)spots.size() - 1)];
    PropDecal d;
    d.type = types[b.rng.Int(0, typeCount - 1)];
    d.part = s.first;
    d.face = s.second;
    d.u = b.rng.Range(0.08f, 0.92f);
    d.v = b.rng.Range(0.08f, 0.85f);
    d.size = scale * b.rng.Range(0.5f, 1.3f);
    d.rotation = d.type == "drip" || d.type == "rust" ? 0.0f : b.rng.Range(0, 360);
    d.opacity = b.rng.Range(0.35f, 0.9f) * glm::mix(0.5f, 1.0f, b.wear);
    b.a.AddDecal(d, b.rng.Next());
  }
}
void Stain(Build &b, const std::vector<Spot> &spots, float scale, bool wet = false) {
  static const char *const dry[] = {"stain", "stain", "drip"}, *const damp[] = {"drip", "stain", "drip"};
  Mark(b, spots, scale, wet ? damp : dry, 3, b.p.F("stains"));
}
void Crack(Build &b, const std::vector<Spot> &spots, float scale) {
  static const char *const types[] = {"crack"};
  if (b.wear > 0.45f)
    Mark(b, spots, scale, types, 1, 0.45f * b.p.F("stains"));
}

enum class Leg { Square, Tapered, Turned, Metal };
Leg LegOf(const std::string &s) { return s == "tapered" ? Leg::Tapered : s == "turned" ? Leg::Turned : s == "metal" ? Leg::Metal : Leg::Square; }

// Leg standing at the origin, `t` thick and `h` high.
void AddLeg(Assembly &a, const std::string &part, Leg style, float h, float t, Surface s) {
  s.grain = 2;
  if (style == Leg::Metal) {
    a.Begin(part, S(Mat::PaintedMetal, vec3(0.16f, 0.17f, 0.18f)));
    a.Cylinder({0, 0.012f, 0}, t * 0.27f, h - 0.012f, 14);
    a.Begin("feet", S(Mat::Rubber, vec3(0.1f)));
    a.Cylinder({0, 0, 0}, t * 0.34f, 0.022f, 14, 0.003f);
    return;
  }
  a.Begin(part, s);
  const float r = t * 0.5f;
  if (style == Leg::Square) {
    a.BoxAt({0, 0, 0}, {t, h, t}, std::min(0.005f, t * 0.12f));
  } else if (style == Leg::Tapered) {
    a.BoxAt({0, h * 0.82f, 0}, {t, h * 0.18f, t}, 0.003f);
    std::vector<Ring> rings;
    for (const vec2 &q : {vec2(0.52f, 0.0f), vec2(0.58f, 0.008f), vec2(0.96f, h * 0.82f)})
      rings.push_back({q.y, r * q.x, r * q.x, 0, 0, 12.0f});
    a.Loft(rings, 24, true, true);
  } else {
    a.BoxAt({0, h * 0.80f, 0}, {t, h * 0.20f, t}, 0.003f);
    const float y = h * 0.80f;
    a.Lathe({{r * 0.55f, 0}, {r * 0.72f, 0.012f}, {r * 0.74f, 0.05f}, {r * 0.45f, 0.075f}, {r * 0.50f, 0.085f}, {r * 0.62f, y * 0.30f}, {r * 0.86f, y * 0.62f},
             {r * 0.92f, y * 0.74f}, {r * 0.60f, y * 0.84f}, {r * 0.52f, y * 0.87f}, {r * 0.88f, y * 0.90f}, {r * 0.94f, y * 0.925f}, {r * 0.88f, y * 0.95f}, {r * 0.55f, y * 0.965f}, {r * 0.62f, y}},
            20, true, false);
  }
}

void AddKnob(Assembly &a, const std::string &part, const Surface &s, float r) { // faces +Z
  With w(a, Turn(90, X));
  a.Begin(part, s);
  a.Lathe({{r * 0.55f, 0}, {r * 0.5f, r * 0.2f}, {r * 0.38f, r * 0.5f}, {r * 0.45f, r * 0.9f}, {r * 0.9f, r * 1.2f}, {r, r * 1.55f}, {r * 0.85f, r * 1.9f}, {r * 0.45f, r * 2.1f}, {0.0005f, r * 2.15f}}, 18, false, false);
}
void AddBarHandle(Assembly &a, const std::string &part, const Surface &s, float length, bool vertical) { // faces +Z
  With w(a, vertical ? mat4(1.0f) : Turn(90, Z));
  a.Begin(part, s);
  const float h = length * 0.5f, d = 0.030f, r = 0.006f;
  std::vector<vec3> path = {{0, -h, 0}, {0, -h, d * 0.6f}, {0, -h + 0.004f, d * 0.88f}, {0, -h + 0.012f, d}, {0, h - 0.012f, d}, {0, h - 0.004f, d * 0.88f}, {0, h, d * 0.6f}, {0, h, 0}};
  a.Tube(path, r, 10, false);
}

// Hinged leaf: origin at the lower hinge corner, extends to +X, front at z = 0.
void AddLeaf(Build &b, const std::string &part, const std::string &style, float w, float h, float t, const Surface &s, const std::string &glass = "glass") {
  Assembly &a = b.a;
  const auto board = [&](vec3 lo, vec3 hi, float bevel, int grain) {
    Surface v = Vary(s, b.rng, s.mat == Mat::Wood ? 0.05f : 0.012f);
    v.grain = grain;
    a.Begin(part, v);
    a.RoundedBox(lo, hi, bevel, 2);
  };
  if (style == "flat") {
    board({0, 0, -t}, {w, h, 0}, 0.0035f, 2);
    return;
  }
  if (style == "planks") {
    const int n = std::max(3, (int)std::lround(w / 0.15f));
    for (int i = 0; i < n; ++i)
      board({w * (float)i / (float)n + 0.0012f, b.rng.Range(0, 0.006f), -t}, {w * (float)(i + 1) / (float)n - 0.0012f, h - b.rng.Range(0, 0.004f), 0}, 0.005f, 2);
    for (const float y : {0.12f, 0.50f, 0.86f})
      board({w * 0.04f, h * y - 0.06f, 0}, {w * 0.96f, h * y + 0.06f, 0.020f}, 0.005f, 1);
    return;
  }
  const float stile = std::min(0.115f, w * 0.17f), rail = std::min(0.13f, h * 0.16f);
  board({0, 0, -t}, {stile, h, 0}, 0.003f, 2);
  board({w - stile, 0, -t}, {w, h, 0}, 0.003f, 2);
  std::vector<float> rails = {0.0f, h - rail}; // low edges
  if (style == "louver") {
    if (h > 1.0f)
      rails.insert(rails.begin() + 1, h * 0.47f);
  } else if (h > 1.0f) {
    rails.insert(rails.begin() + 1, h * 0.43f);
  }
  for (const float y : rails)
    board({stile - 0.001f, y, -t}, {w - stile + 0.001f, y + rail, 0}, 0.003f, 1);
  for (size_t i = 0; i + 1 < rails.size(); ++i) {
    const float y0 = rails[i] + rail, y1 = rails[i + 1], x0 = stile, x1 = w - stile;
    if (style == "louver") {
      const int n = std::max(2, (int)((y1 - y0) / 0.045f));
      for (int k = 0; k < n; ++k) {
        With m(a, Move({0, y0 + (y1 - y0) * ((float)k + 0.5f) / (float)n, -t * 0.5f}) * Turn(38, X));
        board({x0 - 0.001f, -0.024f, -0.004f}, {x1 + 0.001f, 0.024f, 0.004f}, 0.002f, 1);
      }
    } else if (style == "glazed" && i + 2 == rails.size()) {
      a.Begin(glass, S(Mat::Glass, DefaultColor(Mat::Glass)));
      a.RoundedBox({x0, y0, -t * 0.6f}, {x1, y1, -t * 0.4f}, 0.0f, 0);
      board({(x0 + x1) * 0.5f - 0.011f, y0, -t * 0.8f}, {(x0 + x1) * 0.5f + 0.011f, y1, -t * 0.2f}, 0.003f, 2);
      board({x0, (y0 + y1) * 0.5f - 0.011f, -t * 0.8f}, {x1, (y0 + y1) * 0.5f + 0.011f, -t * 0.2f}, 0.003f, 1);
    } else {
      board({x0 - 0.001f, y0 - 0.001f, -t * 0.72f}, {x1 + 0.001f, y1 + 0.001f, -t * 0.28f}, 0.0f, 2);
      const float g = std::min({0.035f, (x1 - x0) * 0.16f, (y1 - y0) * 0.16f});
      board({x0 + g, y0 + g, -t * 0.94f}, {x1 - g, y1 - g, -t * 0.06f}, std::min(0.012f, t * 0.28f), 2);
    }
  }
}

// ---- Books ------------------------------------------------------------------

const std::vector<std::string> &BookTitles() {
  static const std::vector<std::string> t = {
      "Matematika Kelas 7", "Bahasa Indonesia", "Ilmu Pengetahuan Alam", "Sejarah Nusantara", "Kumpulan Puisi", "Laskar Senja", "Kamus Besar", "Fisika Dasar", "Biologi Terpadu",
      "Atlas Dunia", "Rumah di Ujung Jalan", "Hujan Bulan Mei", "Geografi", "Cerita Rakyat Jawa", "Ekonomi SMP", "Seni Budaya", "Malam Tanpa Bintang", "Ensiklopedia Hewan", "Tata Bahasa",
      "Perpustakaan Tua", "Kimia Organik", "Bumi dan Langit", "Jejak Langkah Kecil", "Buku Tahunan 1998", "Aljabar Linear", "Suara dari Sumur", "Panduan Guru", "Dongeng Sebelum Tidur",
      "Pendidikan Jasmani", "Hikayat Lama", "Surat untuk Ibu", "Logika", "Filsafat Timur", "Lorong Sunyi", "Peta Buta", "Kesehatan Remaja", "Kebun Belakang", "Musik Tradisi", "Catatan Harian", "Bahasa Inggris 2"};
  return t;
}
std::vector<std::string> TitleList(const std::string &text) {
  std::vector<std::string> out;
  std::string cur;
  for (const char c : text + ";")
    if (c == ';' || c == '\n') {
      const size_t a = cur.find_first_not_of(" \t"), e = cur.find_last_not_of(" \t");
      if (a != std::string::npos)
        out.push_back(cur.substr(a, e - a + 1));
      cur.clear();
    } else {
      cur += c;
    }
  return out.empty() ? BookTitles() : out;
}
std::string WrapText(const std::string &text, size_t width) {
  std::string out;
  size_t line = 0;
  for (size_t i = 0; i < text.size();) {
    size_t e = text.find(' ', i);
    if (e == std::string::npos)
      e = text.size();
    if (line && line + e - i > width) {
      out += '\n';
      line = 0;
    } else if (line) {
      out += ' ';
      ++line;
    }
    out.append(text, i, e - i);
    line += e - i;
    i = e + 1;
  }
  return out;
}

vec3 BookColor(const std::string &palette, Random &rng) {
  static const vec3 mixed[] = {{0.49f, 0.16f, 0.15f}, {0.15f, 0.25f, 0.40f}, {0.19f, 0.36f, 0.27f}, {0.77f, 0.60f, 0.25f}, {0.80f, 0.76f, 0.65f}, {0.24f, 0.22f, 0.24f}, {0.55f, 0.33f, 0.19f}, {0.35f, 0.24f, 0.40f}, {0.66f, 0.36f, 0.20f}, {0.35f, 0.48f, 0.53f}};
  static const vec3 textbook[] = {{0.16f, 0.42f, 0.66f}, {0.79f, 0.25f, 0.21f}, {0.93f, 0.72f, 0.21f}, {0.25f, 0.56f, 0.36f}, {0.90f, 0.89f, 0.84f}, {0.87f, 0.47f, 0.19f}, {0.44f, 0.31f, 0.55f}, {0.33f, 0.64f, 0.68f}};
  static const vec3 antique[] = {{0.34f, 0.18f, 0.12f}, {0.42f, 0.14f, 0.12f}, {0.17f, 0.24f, 0.18f}, {0.15f, 0.17f, 0.25f}, {0.25f, 0.18f, 0.14f}, {0.48f, 0.34f, 0.20f}, {0.20f, 0.19f, 0.18f}};
  static const vec3 pastel[] = {{0.83f, 0.68f, 0.66f}, {0.67f, 0.77f, 0.80f}, {0.74f, 0.81f, 0.67f}, {0.89f, 0.83f, 0.66f}, {0.76f, 0.69f, 0.80f}, {0.88f, 0.86f, 0.81f}};
  vec3 c = palette == "textbook" ? textbook[rng.Int(0, 7)] : palette == "antique" ? antique[rng.Int(0, 6)] : palette == "pastel" ? pastel[rng.Int(0, 5)] : mixed[rng.Int(0, 9)];
  return ShiftColor(c, rng.Signed(0.012f), rng.Signed(0.15f), rng.Signed(0.14f));
}

struct Book {
  float t, h, w;
  vec3 color, paper{0.89f, 0.85f, 0.75f};
  bool hard = true, antique = false;
  std::string title;
  float density = 1.0f; // of the covers; the spine gets more
};

// Upright: spine faces +Z at z = 0, x from 0 to t. The front cover is on +X.
void AddBook(Assembly &a, Random &rng, const Book &k, const std::string &covers, const std::string &pages, std::string *author = nullptr, bool cover = false) {
  const float board = k.hard ? 0.0027f : 0.0007f, lip = k.hard ? 0.0032f : 0.0004f;
  Surface s = k.hard ? S(k.antique ? Mat::Leather : Mat::Cloth, k.color) : S(Mat::Paper, k.color, 0.55f);
  s.seed = rng.Next() | 1u;
  s.density = k.density;
  s.wear = 1.15f;
  const unsigned outer = Face::All;
  a.Begin(covers, s);
  a.RoundedBox({0, 0, -k.w}, {board, k.h, -0.004f}, board * 0.35f, 1, glm::ivec3(1), outer);
  const int right = a.ChartCount();
  a.RoundedBox({k.t - board, 0, -k.w}, {k.t, k.h, -0.004f}, board * 0.35f, 1, glm::ivec3(1), outer);
  const int frontCover = right + 2; // Front, Back, Right
  Surface spine = s;
  spine.density = k.density * 1.9f;
  a.Begin(covers, spine);
  const int spineChart = a.ChartCount();
  a.RoundedBox({0, 0, -0.006f}, {k.t, k.h, 0}, k.hard ? std::min(0.0042f, k.t * 0.42f) : 0.0008f, k.hard ? 2 : 1, glm::ivec3(1), Face::All);
  Surface paper = S(Mat::Pages, k.paper, 1.0f, 2, k.density * 0.9f);
  paper.seed = rng.Next() | 1u;
  a.Begin(pages, paper);
  a.RoundedBox({board, lip, -k.w + lip}, {k.t - board, k.h - lip, -0.005f}, 0.0f, 0, glm::ivec3(1), Face::Back | Face::Top | Face::Bottom);

  const vec3 gold(0.80f, 0.64f, 0.32f);
  const vec3 ink = k.antique ? gold : Lum(k.color) > 0.46f ? vec3(0.13f, 0.12f, 0.13f) : rng.Chance(0.5f) ? vec3(0.92f, 0.89f, 0.80f) : gold;
  if (k.antique) { // raised bands
    Surface band = spine;
    band.color *= 0.88f;
    a.Begin(covers, band);
    for (const float y : {0.16f, 0.34f, 0.72f, 0.88f})
      a.RoundedBox({0.0006f, k.h * y, -0.003f}, {k.t - 0.0006f, k.h * y + 0.0045f, 0.0016f}, 0.0012f, 1, glm::ivec3(1), Face::Front | Face::Top | Face::Bottom);
  } else if (rng.Chance(0.55f) && k.t > 0.012f) { // printed bands
    Surface band = spine;
    band.color = Lum(k.color) > 0.5f ? k.color * 0.55f : glm::mix(k.color, vec3(0.90f, 0.85f, 0.70f), 0.7f);
    a.Begin(covers, band);
    for (const float y : {0.10f, 0.86f})
      a.RoundedBox({0.0016f, k.h * y, -0.002f}, {k.t - 0.0016f, k.h * (y + 0.035f), 0.0003f}, 0.0003f, 1, glm::ivec3(1), Face::Front);
  }
  if (!k.title.empty() && k.t > 0.009f) {
    PropDecal d;
    d.type = "text";
    d.text = k.title;
    d.color = ColorToHex(ink);
    d.rotation = 90.0f;
    d.opacity = 0.95f;
    d.v = k.antique ? 0.47f : 0.48f;
    a.AddDecalAt(spineChart, d, rng.Next(), {k.h * (k.antique ? 0.34f : 0.68f), k.t * 0.50f});
  }
  if (cover && !k.title.empty()) {
    PropDecal d;
    d.type = "text";
    d.text = WrapText(k.title, 11);
    d.color = ColorToHex(ink);
    d.v = 0.30f;
    a.AddDecalAt(frontCover, d, rng.Next(), {k.w * 0.74f, k.h * 0.28f});
    if (author && !author->empty()) {
      d.text = *author;
      d.v = 0.86f;
      a.AddDecalAt(frontCover, d, rng.Next(), {k.w * 0.6f, k.h * 0.055f});
    }
  }
}

Book RandomBook(Random &rng, const std::string &palette, const std::vector<std::string> &titles, float size) {
  Book k;
  k.antique = palette == "antique" || (palette == "mixed" && rng.Chance(0.15f));
  k.hard = k.antique || rng.Chance(palette == "textbook" ? 0.3f : 0.62f);
  k.h = size * rng.Range(0.78f, 1.12f);
  k.w = k.h * rng.Range(0.66f, 0.76f);
  k.t = rng.Chance(0.22f) ? rng.Range(0.036f, 0.058f) : rng.Range(0.012f, 0.034f);
  k.color = BookColor(k.antique ? "antique" : palette, rng);
  k.paper = ShiftColor({0.89f, 0.85f, 0.74f}, 0, rng.Signed(0.3f), rng.Range(-0.12f, 0.04f));
  k.title = titles[(size_t)rng.Int(0, (int)titles.size() - 1)];
  return k;
}

// Pile on y = 0 around the origin, spines towards +Z. Returns its height.
float AddBookPile(Assembly &a, Random &rng, int count, float size, float mess, const std::string &palette, const std::vector<std::string> &titles, const std::string &covers, const std::string &pages, float maxHeight, float density, float maxTurn = 90.0f) {
  float y = 0.0f;
  float scale = 1.12f;
  for (int i = 0; i < count; ++i) {
    Book k = RandomBook(rng, palette, titles, size * scale);
    scale = std::max(0.82f, scale - 0.24f / (float)std::max(1, count)); // big ones below
    k.density = density;
    if (y + k.t > maxHeight)
      break;
    const float turn = std::clamp(rng.Signed(4.0f + 22.0f * mess), -maxTurn, maxTurn);
    // Lay it on its left board: thickness points up, height runs along X.
    With m(a, Move({rng.Signed(0.05f * size * mess), y, rng.Signed(0.05f * size * mess)}) * Turn(turn + (rng.Chance(0.25f * mess) && maxTurn > 45 ? 180.0f : 0.0f), Y) *
                  Move({k.h * 0.5f, 0, k.w * 0.5f}) * Turn(90, Z));
    AddBook(a, rng, k, covers, pages);
    y += k.t;
  }
  return y;
}

// ---- Small things that fill shelves and tables ------------------------------

std::vector<vec2> VaseProfile(const std::string &shape, float h, float r) { // outside, bottom to lip
  if (shape == "bottle")
    return {{r * 0.62f, 0}, {r * 0.70f, h * 0.01f}, {r * 0.95f, h * 0.14f}, {r, h * 0.28f}, {r * 0.90f, h * 0.42f}, {r * 0.50f, h * 0.58f}, {r * 0.30f, h * 0.70f}, {r * 0.27f, h * 0.88f}, {r * 0.36f, h * 0.975f}, {r * 0.38f, h}};
  if (shape == "bowl")
    return {{r * 0.42f, 0}, {r * 0.44f, h * 0.05f}, {r * 0.40f, h * 0.09f}, {r * 0.70f, h * 0.22f}, {r * 0.95f, h * 0.50f}, {r * 1.06f, h * 0.80f}, {r * 1.09f, h}};
  if (shape == "urn")
    return {{r * 0.58f, 0}, {r * 0.60f, h * 0.04f}, {r * 0.34f, h * 0.10f}, {r * 0.32f, h * 0.15f}, {r * 0.70f, h * 0.30f}, {r, h * 0.55f}, {r * 0.98f, h * 0.70f}, {r * 0.70f, h * 0.82f}, {r * 0.62f, h * 0.88f}, {r * 0.86f, h * 0.97f}, {r * 0.88f, h}};
  return {{r * 0.55f, 0}, {r * 0.60f, h * 0.015f}, {r * 0.74f, h * 0.15f}, {r * 0.96f, h * 0.38f}, {r, h * 0.52f}, {r * 0.86f, h * 0.70f}, {r * 0.55f, h * 0.84f}, {r * 0.50f, h * 0.90f}, {r * 0.66f, h * 0.985f}, {r * 0.68f, h}};
}
std::vector<vec2> Smoothed(const std::vector<vec2> &p, int steps) { // Catmull-Rom through the points
  std::vector<vec2> out;
  for (size_t i = 0; i + 1 < p.size(); ++i) {
    const vec2 a = p[i ? i - 1 : 0], b = p[i], c = p[i + 1], d = p[std::min(i + 2, p.size() - 1)];
    for (int k = 0; k < steps; ++k) {
      const float t = (float)k / (float)steps;
      vec2 q = 0.5f * (2.0f * b + (c - a) * t + (2.0f * a - 5.0f * b + 4.0f * c - d) * t * t + (3.0f * b - a - 3.0f * c + d) * t * t * t);
      q.x = std::max(q.x, 0.001f);
      out.push_back(q);
    }
  }
  out.push_back(p.back());
  return out;
}
void AddHollow(Assembly &a, std::vector<vec2> outside, float wall, float bottom, int segments) {
  const size_t n = outside.size();
  outside.push_back({outside[n - 1].x - wall * 0.5f, outside[n - 1].y + wall * 0.35f});
  for (size_t i = n; i-- > 0;)
    if (outside[i].y > bottom)
      outside.push_back({std::max(0.002f, outside[i].x - wall), outside[i].y});
  const vec2 last = outside.back();
  outside.push_back({last.x * 0.7f, bottom});
  outside.push_back({0.0005f, bottom});
  a.Lathe(outside, segments, true, false);
}
void AddVase(Assembly &a, const std::string &part, const Surface &s, const std::string &shape, float h, float r, int segments) {
  a.Begin(part, s);
  AddHollow(a, Smoothed(VaseProfile(shape, h, r), 3), std::max(0.003f, r * 0.07f), h * 0.35f, segments);
}
void AddJar(Assembly &a, Random &rng, const std::string &part, float h, float r) {
  const bool can = rng.Chance(0.4f);
  Surface body = can ? S(Mat::Metal, {0.62f, 0.62f, 0.62f}) : S(Mat::Glass, glm::mix(vec3(0.30f, 0.38f, 0.36f), vec3(0.45f, 0.30f, 0.15f), rng()));
  body.seed = rng.Next() | 1u;
  a.Begin(part, body);
  if (can) {
    a.Lathe({{r * 0.97f, 0}, {r, 0.002f}, {r, 0.005f}, {r * 0.97f, 0.007f}, {r * 0.97f, h - 0.007f}, {r, h - 0.005f}, {r, h - 0.001f}, {r * 0.95f, h}, {r * 0.93f, h - 0.004f}}, 20);
    Surface wrap = S(Mat::Paper, BookColor("textbook", rng), 0.8f);
    wrap.seed = rng.Next() | 1u;
    a.Begin(part, wrap);
    a.Lathe({{r * 0.975f, h * 0.12f}, {r * 0.975f, h * 0.88f}}, 20, false, false);
  } else {
    a.Lathe({{r * 0.9f, 0}, {r, 0.006f}, {r, h * 0.72f}, {r * 0.93f, h * 0.79f}, {r * 0.78f, h * 0.84f}, {r * 0.78f, h * 0.86f}}, 20);
    Surface lid = S(Mat::PaintedMetal, rng.Chance(0.5f) ? vec3(0.62f, 0.20f, 0.17f) : vec3(0.72f, 0.66f, 0.45f));
    lid.seed = rng.Next() | 1u;
    a.Begin(part, lid);
    a.Cylinder({0, h * 0.85f, 0}, r * 0.84f, h * 0.15f, 20, 0.002f);
  }
}
void AddCarton(Assembly &a, Random &rng, const std::string &part, const vec3 &size) {
  Surface s = S(Mat::Paper, ShiftColor({0.62f, 0.47f, 0.31f}, 0, rng.Signed(0.1f), rng.Signed(0.14f)), 0.95f);
  s.seed = rng.Next() | 1u;
  a.Begin(part, s);
  const int chart = a.ChartCount();
  a.BoxAt({0, 0, 0}, size, 0.0035f, 2);
  Surface tape = S(Mat::Plastic, {0.74f, 0.63f, 0.43f}, 0.8f);
  tape.seed = rng.Next() | 1u;
  a.Begin(part, tape);
  a.RoundedBox({-size.x * 0.5f - 0.0004f, size.y * 0.72f, -0.022f}, {size.x * 0.5f + 0.0004f, size.y + 0.0006f, 0.022f}, 0.0003f, 1);
  if (rng.Chance(0.6f)) {
    static const char *const words[] = {"ARSIP", "ALAT", "BUKU", "LAB", "2007", "RUSAK", "P3K"};
    PropDecal d;
    d.type = rng.Chance(0.5f) ? "label" : "text";
    d.text = words[rng.Int(0, 6)];
    d.size = std::min(size.x * 0.5f, 0.16f);
    d.u = rng.Range(0.35f, 0.65f);
    d.v = rng.Range(0.45f, 0.65f);
    d.rotation = rng.Signed(4);
    a.AddDecalAt(chart, d, rng.Next());
  }
}
void AddPaperBall(Assembly &a, Random &rng, const std::string &part, const vec3 &at, float r) {
  Surface s = S(Mat::Paper, ShiftColor({0.84f, 0.82f, 0.76f}, 0, 0, rng.Signed(0.12f)));
  s.seed = rng.Next() | 1u;
  a.Begin(part, s);
  a.Blob(at, vec3(r) * vec3(1, rng.Range(0.75f, 1), rng.Range(0.8f, 1)), 0.42f, rng.Next(), 7);
}

// ---- Bathroom ---------------------------------------------------------------

void AddPipe(Assembly &a, const std::string &part, const Surface &s, const std::vector<vec3> &corners, float r, float bend, int segments = 12) {
  std::vector<vec3> path = {corners.front()};
  for (size_t i = 1; i + 1 < corners.size(); ++i) {
    const vec3 in = glm::normalize(corners[i - 1] - corners[i]), out = glm::normalize(corners[i + 1] - corners[i]);
    const float k = std::min({bend, glm::length(corners[i - 1] - corners[i]) * 0.49f, glm::length(corners[i + 1] - corners[i]) * 0.49f});
    for (int j = 0; j <= 5; ++j) {
      const float t = (float)j / 5.0f;
      const vec3 p = corners[i] + in * k, q = corners[i] + out * k;
      path.push_back(glm::mix(glm::mix(p, corners[i], t), glm::mix(corners[i], q, t), t));
    }
  }
  path.push_back(corners.back());
  a.Begin(part, s);
  a.Tube(path, r, segments);
}

void BuildSquatToilet(Build &b) {
  Assembly &a = b.a;
  const float w = b.p.F("width") * 0.62f, d = b.p.F("depth") * 0.46f, h = 0.20f;
  Surface ceramic = S(Mat::Ceramic, b.p.C("color"));
  const auto ring = [&](float rx, float rz, float y, float power, float cz = 0.0f) { return Ring{y, rx, rz, 0, cz, power}; };
  a.Begin("bowl", ceramic);
  a.Loft({ring(w * 0.97f, d * 0.98f, 0, 9), ring(w, d, 0.01f, 9), ring(w, d, h - 0.012f, 9), ring(w - 0.004f, d - 0.004f, h - 0.003f, 9), ring(w - 0.013f, d - 0.013f, h, 9),
          ring(w * 0.52f, d * 0.80f, h, 3.2f), ring(w * 0.47f, d * 0.775f, h - 0.006f, 2.8f), ring(w * 0.44f, d * 0.75f, h - 0.03f, 2.6f)}, 48, false, false);
  const int inner = a.ChartCount();
  a.Loft({ring(w * 0.44f, d * 0.75f, h - 0.03f, 2.6f), ring(w * 0.40f, d * 0.70f, h - 0.09f, 2.4f), ring(w * 0.30f, d * 0.55f, h - 0.135f, 2.2f, 0.02f), ring(w * 0.16f, d * 0.20f, h - 0.16f, 2, 0.06f), ring(0.001f, 0.001f, h - 0.165f, 2, 0.06f)}, 40, false, false);
  a.Begin("water", S(Mat::Water, DefaultColor(Mat::Water)));
  a.Loft({ring(w * 0.27f, d * 0.46f, h - 0.14f, 2.2f, 0.02f), ring(0.001f, 0.001f, h - 0.14f, 2.2f, 0.02f)}, 28, false, false);
  for (const float side : {-1.0f, 1.0f}) { // ribbed foot rests
    a.Begin("foot_rest", ceramic);
    for (int i = 0; i < 7; ++i)
      a.RoundedBox({side * w * 0.74f - w * 0.15f, h - 0.002f, -d * 0.30f + (float)i * d * 0.13f}, {side * w * 0.74f + w * 0.15f, h + 0.006f, -d * 0.30f + (float)i * d * 0.13f + d * 0.07f}, 0.004f, 2);
  }
  if (b.p.B("pipe")) {
    const Surface chrome = S(Mat::Chrome, DefaultColor(Mat::Chrome));
    AddPipe(a, "pipe", chrome, {{0, h - 0.02f, -d + 0.05f}, {0, 0.95f, -d + 0.05f}, {0, 0.95f, -d - 0.05f}}, 0.014f, 0.05f);
    With m(a, Move({0, 0.78f, -d + 0.064f}));
    AddKnob(a, "valve", chrome, 0.022f);
  }
  const int streaks = (int)std::lround(b.p.F("limescale") * b.wear * 9.0f);
  for (int i = 0; i < streaks; ++i) {
    PropDecal s;
    s.type = "drip";
    s.u = b.rng();
    s.v = b.rng.Range(0.55f, 0.85f);
    s.size = b.rng.Range(0.07f, 0.13f);
    s.rotation = 180;
    s.color = "#6B4A1E";
    a.AddDecalAt(inner, s, b.rng.Next());
  }
  Stain(b, {{"bowl", "front"}, {"bowl", "left"}, {"bowl", "right"}}, 0.10f, true);
}

void BuildToilet(Build &b) {
  if (b.p.S("style") == "squat")
    return BuildSquatToilet(b);
  Assembly &a = b.a;
  const float W = b.p.F("width") * 0.5f, D = b.p.F("depth"), H = b.p.F("rim_height"), sq = b.p.F("squareness");
  const float tankW = b.p.F("tank_width"), tankH = b.p.F("tank_height");
  const float back = -D * 0.5f + 0.012f, tankFront = back + 0.175f, hinge = tankFront + 0.066f, front = D * 0.5f;
  const float cz = (hinge - 0.03f + front) * 0.5f, L = (front - hinge + 0.03f) * 0.5f;
  const float pw = 2.15f + 2.6f * sq, foot = 2.4f + 3.5f * sq;
  Surface ceramic = S(Mat::Ceramic, b.p.C("color"));
  const auto ring = [&](float rx, float rz, float y, float z, float power) { return Ring{y, rx, rz, 0, z, power}; };

  // Foot, waist and bowl in one skin up to the rolled rim.
  const float fz = glm::mix(back + 0.09f, cz, 0.55f), waist = glm::mix(0.52f, 0.80f, sq);
  std::vector<Ring> skin = {ring(W * 0.66f, L * 0.98f, 0, fz - 0.01f, foot), ring(W * 0.68f, L, 0.008f, fz - 0.01f, foot), ring(W * 0.67f, L * 0.985f, 0.035f, fz - 0.01f, foot),
                            ring(W * (waist + 0.06f), L * 0.90f, 0.06f, fz - 0.005f, foot), ring(W * waist, L * 0.83f, H * 0.30f, fz, foot - 0.2f), ring(W * (waist + 0.04f), L * 0.85f, H * 0.45f, glm::mix(fz, cz, 0.28f), pw),
                            ring(W * 0.74f, L * 0.87f, H * 0.62f, glm::mix(fz, cz, 0.7f), pw), ring(W * 0.90f, L * 0.95f, H * 0.78f, cz - 0.004f, pw), ring(W * 0.975f, L * 0.99f, H * 0.89f, cz, pw),
                            ring(W, L, H - 0.022f, cz, pw), ring(W, L, H - 0.012f, cz, pw), ring(W - 0.004f, L - 0.004f, H - 0.004f, cz, pw), ring(W - 0.013f, L - 0.013f, H, cz, pw),
                            ring(W - 0.042f, L - 0.042f, H, cz, pw), ring(W - 0.050f, L - 0.050f, H - 0.006f, cz, pw), ring(W - 0.052f, L - 0.052f, H - 0.03f, cz, pw)};
  a.Begin("bowl", ceramic);
  a.Loft(skin, 48, false, false);
  const int inner = a.ChartCount();
  a.Loft({ring(W - 0.052f, L - 0.052f, H - 0.03f, cz, pw), ring(W - 0.045f, L - 0.045f, H - 0.045f, cz, pw), ring(W - 0.060f, L - 0.062f, H - 0.09f, cz, pw), ring(W * 0.50f, L * 0.56f, H - 0.16f, cz - 0.025f, 2.1f),
          ring(W * 0.32f, L * 0.30f, H - 0.205f, cz - 0.06f, 2), ring(W * 0.16f, L * 0.15f, H - 0.235f, cz - 0.08f, 2), ring(0.001f, 0.001f, H - 0.24f, cz - 0.08f, 2)}, 44, false, false);
  // Deck that carries the tank.
  const float deckW = std::min(tankW * 0.44f, W * 0.92f);
  a.Loft({ring(W * 0.52f, (hinge - back) * 0.42f, H * 0.42f, (back + hinge) * 0.5f + 0.02f, 5), ring(deckW * 0.94f, (hinge - back) * 0.5f, H * 0.80f, (back + hinge) * 0.5f + 0.015f, 6),
          ring(deckW, (hinge - back) * 0.53f, H * 0.90f, (back + hinge) * 0.5f + 0.015f, 7), ring(deckW, (hinge - back) * 0.53f, H - 0.008f, (back + hinge) * 0.5f + 0.015f, 7), ring(deckW - 0.008f, (hinge - back) * 0.53f - 0.008f, H, (back + hinge) * 0.5f + 0.015f, 7)}, 32, true, true);
  a.Begin("water", S(Mat::Water, DefaultColor(Mat::Water)));
  a.Loft({ring(W * 0.42f, L * 0.45f, H - 0.18f, cz - 0.04f, 2), ring(0.001f, 0.001f, H - 0.18f, cz - 0.04f, 2)}, 28, false, false);

  Surface seat = S(Mat::Plastic, b.p.C("seat_color"), 0.75f);
  const float y0 = H + 0.005f, ox = W + 0.004f, oz = L + 0.005f;
  const auto rim = [&](float off, float y) { return ring(ox - off, oz - off, y, cz, pw); };
  float top = y0;
  if (b.p.B("seat")) {
    a.Begin("seat", seat);
    const float in = std::min(0.085f, W * 0.46f);
    a.Loft({rim(0.008f, y0), rim(0.001f, y0 + 0.004f), rim(0, y0 + 0.010f), rim(0.004f, y0 + 0.016f), rim(0.014f, y0 + 0.021f), rim(in * 0.55f, y0 + 0.022f), rim(in - 0.012f, y0 + 0.016f), rim(in - 0.002f, y0 + 0.009f), rim(in, y0 + 0.004f), rim(in - 0.006f, y0), rim(0.008f, y0)}, 48, false, false);
    for (const float x : {-1.0f, 1.0f})
      for (const float z : {-0.45f, 0.62f}) {
        a.Begin("seat_pads", S(Mat::Rubber, vec3(0.22f)));
        a.BoxAt({x * (W - 0.03f) * (z > 0 ? 0.78f : 0.96f), H - 0.001f, cz + z * L}, {0.022f, 0.008f, 0.03f}, 0.003f, 1);
      }
    top = y0 + 0.023f;
  }
  const std::string lid = b.p.S("lid");
  if (lid != "missing") {
    const float angle = lid == "open" ? -90.0f - glm::degrees(std::atan(0.022f / (tankH + 0.04f))) * b.rng.Range(0.3f, 0.95f) : 0.0f;
    With m(a, Move({0, top, hinge - 0.008f}) * Turn(angle, X) * Move({0, -top, -hinge + 0.008f}));
    a.Begin("lid", seat);
    a.Loft({rim(0.014f, top + 0.006f), rim(0.010f, top + 0.001f), rim(0.002f, top), rim(0, top + 0.004f), rim(0, top + 0.010f), rim(0.006f, top + 0.016f), rim(0.022f, top + 0.0205f), rim(0.075f, top + 0.024f), rim(W * 0.75f, top + 0.026f)}, 48, true, true);
  }
  if (b.p.B("seat") || lid != "missing")
    for (const float x : {-0.075f, 0.075f}) {
      With m(a, Move({x - 0.02f, top - 0.004f, hinge - 0.010f}) * Turn(-90, Z));
      a.Begin("hinges", S(Mat::Chrome, DefaultColor(Mat::Chrome)));
      a.Cylinder({0, 0, 0}, 0.0095f, 0.04f, 14, 0.002f);
    }

  // Tank, slightly wider at the top, with an overhanging cover.
  const float tz = (back + tankFront) * 0.5f, td = (tankFront - back) * 0.5f, tw = tankW * 0.5f, tp = 7.0f + 4.0f * sq;
  a.Begin("tank", ceramic);
  a.Loft({ring(tw * 0.86f, td * 0.86f, H - 0.002f, tz, tp), ring(tw * 0.90f, td * 0.92f, H + 0.012f, tz, tp), ring(tw * 0.95f, td * 0.97f, H + tankH * 0.35f, tz, tp), ring(tw * 0.975f, td * 0.985f, H + tankH * 0.90f, tz, tp)}, 48, true, true);
  const float ty = H + tankH * 0.90f;
  a.Begin("tank_lid", ceramic);
  a.Loft({ring(tw * 0.97f, td * 0.97f, ty - 0.001f, tz, tp), ring(tw + 0.004f, td + 0.004f, ty + 0.002f, tz, tp), ring(tw + 0.007f, td + 0.007f, ty + 0.010f, tz, tp), ring(tw + 0.006f, td + 0.006f, ty + 0.024f, tz, tp), ring(tw - 0.002f, td - 0.002f, ty + 0.033f, tz, tp), ring(tw - 0.02f, td - 0.02f, ty + 0.037f, tz, tp)}, 48, true, true);
  const Surface chrome = S(Mat::Chrome, DefaultColor(Mat::Chrome));
  if (b.p.S("flush") == "button") {
    With m(a, Move({0, ty + 0.036f, tz}));
    a.Begin("flush_button", chrome);
    a.Lathe({{0.034f, 0}, {0.034f, 0.004f}, {0.030f, 0.0065f}, {0.0285f, 0.0035f}, {0.0005f, 0.0035f}}, 32, false, false);
  } else {
    With m(a, Move({-tw * 0.66f, H + tankH * 0.72f, tankFront - 0.004f}));
    a.Begin("flush_lever", chrome);
    {
      With r(a, Turn(90, X));
      a.Lathe({{0.017f, 0}, {0.017f, 0.006f}, {0.010f, 0.010f}, {0.0095f, 0.022f}, {0.0005f, 0.023f}}, 20, false, false);
    }
    a.Tube({{0, 0, 0.018f}, {0.03f, -0.002f, 0.021f}, {0.06f, -0.010f, 0.022f}, {0.085f, -0.022f, 0.020f}}, 0.0055f, 10, true, 0.0075f);
  }
  if (b.p.B("pipe")) {
    const float px = -tw * 0.62f;
    AddPipe(a, "pipe", chrome, {{px - 0.07f, 0.16f, back - 0.005f}, {px - 0.07f, 0.16f, back + 0.06f}, {px - 0.07f, 0.24f, back + 0.06f}, {px, 0.30f, tz}, {px, H + 0.004f, tz}}, 0.0055f, 0.03f, 10);
    a.Begin("valve", chrome);
    {
      With m(a, Move({px - 0.07f, 0.16f, back - 0.004f}) * Turn(90, X));
      a.Lathe({{0.027f, 0}, {0.026f, 0.004f}, {0.012f, 0.008f}, {0.012f, 0.05f}, {0.0005f, 0.052f}}, 20, true, false);
    }
    With m(a, Move({px - 0.07f, 0.16f, back + 0.045f}));
    a.Blob({0, 0, 0.022f}, {0.018f, 0.011f, 0.008f}, 0.0f, 3u, 5);
  }
  for (const float x : {-1.0f, 1.0f}) {
    With m(a, Move({x * W * 0.60f, 0.028f, fz - 0.05f}) * Turn(x * -52.0f, Z));
    a.Begin("bolt_caps", S(Mat::Plastic, vec3(0.86f)));
    a.Lathe({{0.013f, 0}, {0.0125f, 0.006f}, {0.008f, 0.011f}, {0.0005f, 0.0125f}}, 14, false, false);
  }

  // Limescale and worse runs from under the rim down to the water line.
  const float dirt = b.p.F("limescale") * b.wear;
  const int streaks = (int)std::lround(dirt * 16.0f);
  for (int i = 0; i < streaks; ++i) {
    PropDecal d;
    d.type = i % 5 == 4 ? "stain" : "drip";
    d.u = b.rng.Chance(0.5f) ? b.rng.Range(-0.12f, 0.12f) + (b.rng.Chance(0.5f) ? 1.0f : 0.0f) : b.rng();
    d.u = std::clamp(d.u, 0.02f, 0.98f);
    d.v = b.rng.Range(0.45f, 0.78f);
    d.size = b.rng.Range(0.07f, 0.17f);
    d.rotation = 180.0f;
    d.color = b.rng.Chance(0.5f) ? "#6E4B1C" : "#54431F";
    d.opacity = b.rng.Range(0.45f, 0.95f);
    a.AddDecalAt(inner, d, b.rng.Next());
  }
  Stain(b, {{"tank", "front"}, {"bowl", "front"}, {"bowl", "left"}, {"bowl", "right"}, {"tank_lid", "top"}, {"lid", lid == "open" ? "front" : "top"}, {"seat", "front"}}, 0.11f, true);
  Crack(b, {{"tank", "front"}, {"tank_lid", "top"}, {"bowl", "right"}}, 0.16f);
  if (b.wear > 0.5f && b.p.B("pipe")) {
    PropDecal d;
    d.type = "rust";
    d.part = "tank";
    d.face = "front";
    d.u = 0.2f;
    d.v = 0.9f;
    d.size = 0.05f;
    a.AddDecal(d, b.rng.Next());
  }
}

void BuildSink(Build &b) {
  Assembly &a = b.a;
  const float W = b.p.F("width") * 0.5f, D = b.p.F("depth") * 0.5f, H = b.p.F("height"), pw = 2.3f + 6.0f * b.p.F("squareness");
  const Surface ceramic = S(Mat::Ceramic, b.p.C("color")), chrome = S(Mat::Chrome, DefaultColor(Mat::Chrome));
  const auto ring = [&](float rx, float rz, float y, float z, float p) { return Ring{y, rx, rz, 0, z, p}; };
  a.Begin("basin", ceramic);
  a.Loft({ring(W * 0.30f, D * 0.42f, H - 0.175f, -D * 0.25f, 2.4f), ring(W * 0.62f, D * 0.70f, H - 0.14f, -D * 0.12f, pw * 0.8f + 0.4f), ring(W * 0.90f, D * 0.93f, H - 0.07f, 0, pw), ring(W * 0.985f, D * 0.985f, H - 0.03f, 0, pw), ring(W, D, H - 0.014f, 0, pw),
          ring(W - 0.004f, D - 0.004f, H - 0.004f, 0, pw), ring(W - 0.012f, D - 0.012f, H, 0, pw), ring(W * 0.84f, D * 0.68f, H, D * 0.17f, pw * 0.8f), ring(W * 0.81f, D * 0.655f, H - 0.006f, D * 0.17f, pw * 0.8f)}, 48, true, false);
  const int inner = a.ChartCount();
  a.Loft({ring(W * 0.81f, D * 0.655f, H - 0.006f, D * 0.17f, pw * 0.8f), ring(W * 0.77f, D * 0.62f, H - 0.035f, D * 0.17f, pw * 0.75f + 0.2f), ring(W * 0.64f, D * 0.52f, H - 0.095f, D * 0.14f, 2.5f), ring(W * 0.36f, D * 0.30f, H - 0.128f, D * 0.10f, 2.1f), ring(0.018f, 0.018f, H - 0.135f, D * 0.08f, 2)}, 44, false, false);
  {
    With m(a, Move({0, H - 0.1355f, D * 0.08f}));
    a.Begin("drain", chrome);
    a.Lathe({{0.024f, 0}, {0.023f, 0.003f}, {0.017f, 0.0035f}, {0.014f, 0.001f}}, 20, false, false);
    a.Begin("drain_hole", S(Mat::Rubber, vec3(0.04f)));
    a.Lathe({{0.014f, 0.0012f}, {0.0005f, 0.0005f}}, 16, false, false);
  }
  {
    With m(a, Move({0, H - 0.001f, -D * 0.72f}));
    a.Begin("faucet", chrome);
    a.Lathe({{0.027f, 0}, {0.026f, 0.006f}, {0.018f, 0.010f}, {0.016f, 0.05f}, {0.017f, 0.075f}, {0.012f, 0.082f}, {0.0005f, 0.083f}}, 24, false, false);
    std::vector<vec3> spout;
    for (int i = 0; i <= 10; ++i) {
      const float t = (float)i / 10.0f, an = t * kPi * 0.92f;
      spout.push_back({0, 0.072f + 0.075f * std::sin(an), 0.055f - 0.055f * std::cos(an)});
    }
    a.Tube(spout, 0.0095f, 14, true, 0.0085f);
    if (b.p.S("faucet") == "single") {
      With k(a, Move({0, 0.083f, 0}));
      a.Begin("taps", chrome);
      a.Tube({{0, -0.004f, 0}, {0, 0.018f, 0.002f}, {0.0f, 0.028f, 0.03f}, {0, 0.033f, 0.06f}}, 0.008f, 10, true, 0.006f);
    } else {
      for (const float x : {-0.10f, 0.10f}) {
        With k(a, Move({x, 0, 0}));
        a.Begin("taps", chrome);
        a.Lathe({{0.022f, 0}, {0.021f, 0.005f}, {0.012f, 0.010f}, {0.011f, 0.030f}, {0.0005f, 0.032f}}, 20, false, false);
        for (int i = 0; i < 2; ++i) {
          With q(a, Move({0, 0.036f, 0}) * Turn(90.0f * (float)i + b.rng.Signed(20), Y) * Turn(90, Z));
          a.Cylinder({0, -0.025f, 0}, 0.0055f, 0.05f, 10, 0.002f);
        }
      }
    }
  }
  if (b.p.S("style") == "pedestal") {
    a.Begin("pedestal", ceramic);
    a.Loft({ring(W * 0.46f, D * 0.56f, 0, -D * 0.28f, 3.2f), ring(W * 0.47f, D * 0.57f, 0.01f, -D * 0.28f, 3.2f), ring(W * 0.44f, D * 0.53f, 0.045f, -D * 0.28f, 3.2f), ring(W * 0.30f, D * 0.40f, 0.12f, -D * 0.28f, 3), ring(W * 0.27f, D * 0.37f, H * 0.45f, -D * 0.28f, 3), ring(W * 0.33f, D * 0.42f, H - 0.15f, -D * 0.26f, 3)}, 36, false, false);
  } else {
    AddPipe(a, "pipe", chrome, {{0, H - 0.17f, D * 0.0f}, {0, H - 0.36f, D * 0.0f}, {0, H - 0.36f, -D * 0.42f}, {0, H - 0.27f, -D * 0.42f}, {0, H - 0.27f, -D - 0.0f}}, 0.016f, 0.05f, 14);
    for (const float x : {-1.0f, 1.0f}) {
      With m(a, Move({x * W * 0.62f, 0, 0}) * Turn(-90, Y));
      a.Begin("brackets", S(Mat::PaintedMetal, {0.55f, 0.55f, 0.54f}));
      a.Extrude({{-D, H - 0.13f}, {-D, H - 0.33f}, {-D + 0.02f, H - 0.33f}, {D * 0.1f, H - 0.15f}, {D * 0.1f, H - 0.13f}}, -0.004f, 0.004f, 0.0015f);
    }
  }
  const int streaks = (int)std::lround(b.wear * b.p.F("stains") * 8.0f);
  for (int i = 0; i < streaks; ++i) {
    PropDecal d;
    d.type = i % 3 == 2 ? "stain" : "drip";
    d.u = i % 2 ? b.rng.Range(0.02f, 0.10f) : b.rng();
    d.v = b.rng.Range(0.35f, 0.7f);
    d.size = b.rng.Range(0.06f, 0.14f);
    d.rotation = 180;
    d.color = "#74501F";
    a.AddDecalAt(inner, d, b.rng.Next());
  }
  Stain(b, {{"basin", "front"}, {"basin", "left"}, {"basin", "right"}, {"pedestal", "front"}}, 0.10f, true);
  Crack(b, {{"basin", "front"}, {"pedestal", "front"}}, 0.16f);
}

// ---- Books and shelves ------------------------------------------------------

// Fills one shelf board; the origin is its left front corner, books face +Z.
void FillWithBooks(Build &b, float width, float height, float depth, float fill, float tidy, const std::string &palette, const std::vector<std::string> &titles, bool decor, float density) {
  Assembly &a = b.a;
  Random &rng = b.rng;
  const float mess = 1.0f - tidy;
  const float size = std::min(0.245f, height * 0.84f);
  float x = rng.Range(0.002f, 0.01f) + (rng.Chance(0.5f * (1.0f - fill)) ? rng.Range(0, width * 0.3f) : 0.0f);
  const float end = width - 0.006f;
  float prevHeight = height; // the side panel
  bool decorated = !decor;
  while (x < end - 0.03f) {
    const float room = end - x;
    if (!decorated && room > 0.16f && rng.Chance(0.16f)) { // something between the books
      const float r = std::min(0.055f, depth * 0.28f);
      With m(a, Move({x + r + 0.02f, 0, -depth * 0.42f}) * Turn(rng.Signed(25), Y));
      if (rng.Chance(0.5f)) {
        static const char *const shapes[] = {"classic", "bottle", "urn"};
        Surface glaze = S(Mat::Ceramic, ShiftColor({0.42f, 0.52f, 0.50f}, rng.Signed(0.3f), 0.1f, rng.Signed(0.3f)), 1.3f);
        glaze.seed = rng.Next() | 1u;
        AddVase(a, "decor", glaze, shapes[rng.Int(0, 2)], std::min(height * 0.72f, rng.Range(0.15f, 0.24f)), r, 24);
      } else {
        AddJar(a, rng, "decor", std::min(height * 0.5f, rng.Range(0.09f, 0.14f)), r * 0.75f);
      }
      x += 2.0f * r + 0.05f;
      prevHeight = 0.0f;
      decorated = true;
      continue;
    }
    if (rng.Chance(0.10f + 0.34f * mess) && room > size * 1.15f) { // a lying pile
      With m(a, Move({x + size * 0.58f, 0, -size * 0.38f - rng.Range(0, 0.02f)}));
      AddBookPile(a, rng, rng.Int(2, 4 + (int)(4 * mess)), size * 0.9f, mess * 0.45f, palette, titles, "books", "pages", height * 0.9f, density, 10.0f);
      x += size * 1.18f;
      prevHeight = 0.0f;
      continue;
    }
    const int run = rng.Int(4, 11);
    for (int i = 0; i < run && x < end; ++i) {
      Book k = RandomBook(rng, palette, titles, size);
      k.h = std::min(k.h, height - 0.012f);
      k.w = std::min(k.w, depth - 0.02f);
      k.density = density;
      if (x + k.t > end)
        return;
      const float inset = -0.012f - rng.Range(0.0f, 0.010f + 0.035f * mess);
      const bool lean = i == run - 1 || rng.Chance(0.05f + 0.16f * mess);
      float angle = 0.0f;
      if (lean && prevHeight > 0.05f && rng.Chance(0.25f + 0.75f * mess))
        angle = rng.Range(5.0f, 11.0f + 16.0f * mess);
      const float s = std::sin(glm::radians(angle)), c = std::cos(glm::radians(angle));
      const float shift = angle > 0.0f ? std::min(k.h * s, prevHeight * s / c) : 0.0f;
      if (x + shift + k.t * c > end || k.h * c + k.t * s > height - 0.004f) {
        angle = 0.0f;
      }
      {
        const float push = angle > 0.0f ? shift : 0.0f;
        With m(a, Move({x + push, 0, inset}) * Turn(angle, Z) * Turn(angle > 0 ? 0.0f : rng.Signed(0.6f + 2.2f * mess), Y));
        AddBook(a, rng, k, "books", "pages");
        x += push + (angle > 0.0f ? k.t * c : k.t) + rng.Range(0.0006f, 0.0016f + 0.003f * mess);
      }
      prevHeight = angle > 0.0f ? 0.0f : k.h;
    }
    if (rng.Chance(0.25f + 1.1f * (1.0f - fill))) { // empty stretch
      x += rng.Range(0.05f, 0.10f + 0.55f * width * (1.0f - fill));
      prevHeight = 0.0f;
    }
  }
}

void BuildBookshelf(Build &b) {
  Assembly &a = b.a;
  const float W = b.p.F("width"), H = b.p.F("height"), D = b.p.F("depth"), t = 0.022f;
  const Mat mat = MatOf(b.p.S("material"));
  const bool metal = mat == Mat::Metal, base = b.p.B("cabinet_base"), crown = b.p.B("crown") && !metal;
  const Surface frame = metal ? S(Mat::PaintedMetal, b.p.C("color")) : S(mat, b.p.C("color"));
  const float foot = 0.07f, hw = W * 0.5f, hd = D * 0.5f;
  const auto board = [&](const char *part, vec3 lo, vec3 hi, int grain) {
    Surface s = Vary(frame, b.rng, mat == Mat::Wood ? 0.05f : 0.01f);
    s.grain = grain;
    a.Begin(part, s);
    a.RoundedBox(lo, hi, 0.0022f, 2);
  };
  board("sides", {-hw, 0, -hd}, {-hw + t, H, hd}, 2);
  board("sides", {hw - t, 0, -hd}, {hw, H, hd}, 2);
  board("top", {-hw + (crown ? 0.0f : t), H - t, -hd}, {hw - (crown ? 0.0f : t), H + (crown ? 0.001f : 0.0f), hd}, 1);
  board("plinth", {-hw + t, 0, hd - 0.045f}, {hw - t, foot, hd - 0.025f}, 1);
  if (b.p.B("back_panel")) {
    Surface s = frame;
    s.color *= 0.86f;
    s.grain = 2;
    a.Begin("back", s);
    a.RoundedBox({-hw + t * 0.5f, foot, -hd + 0.002f}, {hw - t * 0.5f, H - t, -hd + 0.008f}, 0, 0);
  }
  if (crown) {
    Surface s = Vary(frame, b.rng, 0.03f);
    s.grain = 1;
    a.Begin("crown", s);
    a.RoundedBox({-hw - 0.012f, H, -hd}, {hw + 0.012f, H + 0.016f, hd + 0.012f}, 0.005f, 2);
    a.RoundedBox({-hw - 0.024f, H + 0.015f, -hd}, {hw + 0.024f, H + 0.034f, hd + 0.024f}, 0.007f, 3);
  }
  const int levels = std::max(1, b.p.I("levels"));
  float y = foot;
  const std::string palette = b.p.S("palette");
  const std::vector<std::string> titles = TitleList(b.p.S("titles"));
  const float baseHeight = base ? std::min(0.62f, H * 0.30f) : 0.0f;
  if (base) {
    board("shelves", {-hw + t, y, -hd + 0.008f}, {hw - t, y + t, hd - 0.022f}, 1);
    const float h = baseHeight - 0.006f, dw = hw - t - 0.0015f;
    const Surface leaf = frame;
    for (const int side : {0, 1}) {
      With m(a, Move({side ? 0.0015f : -hw + t, y + 0.003f, hd - 0.002f}));
      AddLeaf(b, "doors", "panel", dw, h, 0.018f, leaf);
      With k(a, Move({side ? 0.03f : dw - 0.03f, h * 0.72f, 0}));
      AddKnob(a, "handles", S(Mat::Metal, {0.56f, 0.48f, 0.32f}), 0.012f);
    }
    y += baseHeight;
  }
  const float step = (H - t - y) / (float)levels;
  const float sagAmount = b.p.F("sag") * (metal ? 0.25f : 1.0f) * 0.016f * W * W;
  for (int i = 0; i < levels; ++i) {
    const float y0 = y + step * (float)i, inner = W - 2.0f * t;
    const float sag = sagAmount * b.rng.Range(0.5f, 1.3f) * (i || base ? 1.0f : 0.15f);
    const auto bend = [=](float x) { const float u = x / (inner * 0.5f); return -sag * std::max(0.0f, 1.0f - u * u); };
    Surface s = Vary(frame, b.rng, mat == Mat::Wood ? 0.05f : 0.01f);
    s.grain = 1;
    a.Begin("shelves", s);
    a.warp = [=](const vec3 &p) { return p + vec3(0, bend(p.x), 0); };
    a.RoundedBox({-inner * 0.5f, y0, -hd + 0.008f}, {inner * 0.5f, y0 + t * 0.86f, hd - 0.004f}, 0.002f, 2, {10, 1, 1});
    a.warp = nullptr;
    const float clear = step - t * 0.86f;
    if (clear < 0.07f)
      continue;
    std::vector<size_t> before;
    for (const Part &p : a.parts)
      before.push_back(p.verts.size());
    {
      With m(a, Move({-inner * 0.5f, y0 + t * 0.86f, hd - 0.006f}));
      FillWithBooks(b, inner, clear, D - 0.016f, std::clamp(b.p.F("fill") + b.rng.Signed(0.06f), 0.0f, 1.0f), b.p.F("tidiness"), palette, titles, b.p.B("decor"), 1.25f);
    }
    // The contents follow the bent board.
    for (size_t p = 0; p < a.parts.size(); ++p)
      for (size_t v = p < before.size() ? before[p] : 0; v < a.parts[p].verts.size(); ++v)
        a.parts[p].verts[v].pos.y += bend(a.parts[p].verts[v].pos.x);
  }
  Stain(b, {{"sides", "left"}, {"sides", "right"}, {"shelves", "front"}, {"doors", "front"}, {"back", "front"}}, 0.16f);
}

void BuildBook(Build &b) {
  Assembly &a = b.a;
  a.grounded = true;
  Book k;
  k.h = b.p.F("height");
  k.w = b.p.F("width");
  k.t = b.p.F("thickness");
  k.hard = b.p.B("hardcover");
  k.color = b.p.C("color");
  k.paper = b.p.C("page_color");
  k.title = b.p.S("title");
  if (k.title.empty())
    k.title = BookTitles()[(size_t)b.rng.Int(0, (int)BookTitles().size() - 1)];
  std::string author = b.p.S("author");
  const std::string state = b.p.S("state");
  const Surface ribbon = S(Mat::Fabric, {0.58f, 0.13f, 0.12f});
  if (state == "open") {
    const float board = k.hard ? 0.0027f : 0.0008f, half = k.t * 0.5f;
    Surface cover = S(k.hard ? Mat::Cloth : Mat::Paper, k.color, k.hard ? 1.0f : 0.6f);
    a.Begin("cover", cover);
    for (const float s : {-1.0f, 1.0f})
      a.RoundedBox({s > 0 ? 0.004f : -k.w - 0.004f, 0, -k.h * 0.5f}, {s > 0 ? k.w + 0.004f : -0.004f, board, k.h * 0.5f}, board * 0.35f, 1);
    a.RoundedBox({-0.006f, 0, -k.h * 0.5f}, {0.006f, board * 0.8f, k.h * 0.5f}, board * 0.3f, 1);
    static const char *const leftPage = "Malam itu hujan turun sejak senja.\nDi ujung lorong, lampu kelas masih\nmenyala meski semua sudah pulang.\nAku mendengar langkah kecil di tangga,\nberhenti, lalu naik satu anak lagi.\nTidak ada yang menjawab panggilanku.\nPintu di belakangku menutup pelan,\ndan buku ini terbuka di halaman\nyang belum pernah kutulis.";
    static const char *const rightPage = "Tulisannya mirip tulisanku sendiri,\ntetapi tintanya masih basah.\n\"Jangan pulang lewat lorong barat,\"\nbegitu bunyi baris pertama.\nAku membalik lembar berikutnya.\nHanya ada denah sekolah ini,\ndengan satu ruangan tambahan\nyang tidak pernah kulihat.\nDi sana, namaku sudah tertulis.";
    for (const float s : {-1.0f, 1.0f}) {
      const float th = half * b.rng.Range(0.75f, 1.25f), w = k.w - 0.004f;
      std::vector<vec2> top; // from the outer edge to the gutter
      for (int i = 0; i <= 14; ++i) {
        const float u = (float)i / 14.0f; // 0 at the gutter
        const float y = th * (0.12f + 0.95f * (1.0f - std::exp(-u * 9.0f)) - 0.16f * u);
        top.push_back({s * (0.002f + w * u), board + y});
      }
      std::vector<vec2> outline = top;
      if (s > 0)
        std::reverse(outline.begin(), outline.end());
      outline.push_back({outline.back().x, board});
      outline.push_back({outline.front().x, board});
      Surface paper = S(Mat::Pages, k.paper, 1.0f, 1, 1.4f);
      paper.seed = b.rng.Next() | 1u;
      a.Begin("pages", paper);
      a.Extrude(outline, -k.h * 0.5f + 0.003f, k.h * 0.5f - 0.003f);
      // A printed sheet on top of the block.
      Surface sheet = S(Mat::Paper, k.paper * 1.03f, 1.0f, 0, 2.0f);
      sheet.seed = b.rng.Next() | 1u;
      a.Begin("sheet", sheet);
      std::vector<vec2> strip;
      for (const vec2 &q : outline)
        if (strip.size() < top.size())
          strip.push_back(q + vec2(0, 0.0002f));
      for (size_t i = strip.size(); i-- > 0;)
        strip.push_back(strip[i] + vec2(0, 0.0003f));
      const int page = a.ChartCount();
      a.Extrude(strip, -k.h * 0.5f + 0.004f, k.h * 0.5f - 0.004f);
      PropDecal d;
      d.type = "text";
      d.text = s > 0.0f ? rightPage : leftPage;
      d.color = "#2A2622";
      d.rotation = 180;
      const float len = w * 1.05f, total = a.charts[(size_t)page].size.x;
      float first = total, last = 0.0f; // where the strip looks up
      for (const Vertex &v : a.parts.back().verts)
        if (v.normal.y > 0.5f && v.pos.x * s > 0.0f) {
          first = std::min(first, v.st.x);
          last = std::max(last, v.st.x);
        }
      d.u = (first + last) * 0.5f / total;
      d.v = 0.5f;
      a.AddDecalAt(page, d, b.rng.Next(), {len * 0.72f, k.h * 0.66f});
    }
    if (b.p.B("bookmark")) {
      a.Begin("bookmark", ribbon);
      a.Tube({{0.004f, board + half * 0.35f, -k.h * 0.5f + 0.004f}, {0.006f, board + half * 0.45f, 0}, {0.010f, board + half * 0.5f, k.h * 0.45f}, {0.014f, board + 0.002f, k.h * 0.5f + 0.012f}, {0.020f, 0.002f, k.h * 0.5f + 0.05f}}, 0.0016f, 6);
    }
    Stain(b, {{"sheet", "top"}, {"cover", "front"}}, 0.05f);
    return;
  }
  if (state == "standing") {
    With m(a, Move({-k.t * 0.5f, 0, k.w * 0.5f}));
    AddBook(a, b.rng, k, "cover", "pages", &author, true);
  } else {
    // Columns: where the book's x (thickness), y (height) and z (spine) go.
    mat4 m(1.0f);
    m[0] = glm::vec4(0, 1, 0, 0);
    m[1] = glm::vec4(0, 0, -1, 0);
    m[2] = glm::vec4(-1, 0, 0, 0);
    m[3] = glm::vec4(-k.w * 0.5f, 0, k.h * 0.5f, 1);
    With w(a, m);
    AddBook(a, b.rng, k, "cover", "pages", &author, true);
  }
  if (b.p.B("bookmark")) {
    a.Begin("bookmark", ribbon);
    if (state == "standing")
      a.Tube({{0, k.h - 0.004f, -k.w * 0.1f}, {0.001f, k.h + 0.004f, -k.w * 0.1f - 0.004f}, {0.004f, k.h - 0.01f, -k.w * 0.5f - 0.004f}, {0.006f, k.h - 0.05f, -k.w * 0.5f - 0.005f}}, 0.0012f, 6);
    else
      a.Tube({{-k.w * 0.2f, k.t * 0.5f, k.h * 0.5f - 0.005f}, {-k.w * 0.2f, k.t * 0.5f, k.h * 0.5f + 0.01f}, {-k.w * 0.19f, k.t * 0.2f, k.h * 0.5f + 0.022f}, {-k.w * 0.18f, 0.0016f, k.h * 0.5f + 0.035f}, {-k.w * 0.15f, 0.0016f, k.h * 0.5f + 0.055f}}, 0.0013f, 6);
  }
  Stain(b, {{"cover", state == "standing" ? "right" : "top"}, {"cover", "front"}}, 0.05f);
}

void BuildBookStack(Build &b) {
  const int count = b.p.I("count");
  AddBookPile(b.a, b.rng, count, b.p.F("book_size"), 1.0f - b.p.F("tidiness"), b.p.S("palette"), TitleList(b.p.S("titles")), "books", "pages", 10.0f, 1.0f);
  Stain(b, {{"books", "top"}, {"books", "front"}}, 0.06f);
}

// ---- Cupboards --------------------------------------------------------------

void BuildWardrobe(Build &b) {
  Assembly &a = b.a;
  const float W = b.p.F("width"), H = b.p.F("height"), D = b.p.F("depth"), t = 0.024f, hw = W * 0.5f, hd = D * 0.5f;
  const Surface wood = S(MatOf(b.p.S("material")), b.p.C("color"));
  const Surface brass = S(Mat::Metal, b.p.C("handle_color"));
  const float foot = 0.10f, leaf = 0.022f, front = hd - leaf;
  const auto board = [&](const char *part, vec3 lo, vec3 hi, int grain, float bevel = 0.0025f) {
    Surface s = Vary(wood, b.rng, wood.mat == Mat::Wood ? 0.05f : 0.01f);
    s.grain = grain;
    a.Begin(part, s);
    a.RoundedBox(lo, hi, bevel, 2);
  };
  board("sides", {-hw, foot, -hd}, {-hw + t, H, front}, 2);
  board("sides", {hw - t, foot, -hd}, {hw, H, front}, 2);
  board("carcass", {-hw + t, H - t, -hd}, {hw - t, H, front}, 1);
  board("carcass", {-hw + t, foot, -hd}, {hw - t, foot + t, front}, 1);
  board("carcass", {-hw + t, foot, -hd}, {hw - t, H - t, -hd + 0.008f}, 2, 0.0f);
  for (const float x : {-1.0f, 1.0f})
    for (const float z : {-1.0f, 1.0f}) {
      With m(a, Move({x * (hw - 0.045f), 0, z * (hd - 0.05f)}));
      a.Begin("feet", wood);
      a.Lathe({{0.020f, 0}, {0.026f, 0.008f}, {0.034f, 0.04f}, {0.038f, 0.065f}, {0.030f, 0.08f}, {0.036f, foot}}, 20);
    }
  if (b.p.B("crown")) {
    board("crown", {-hw - 0.014f, H, -hd}, {hw + 0.014f, H + 0.022f, hd + 0.010f}, 1, 0.006f);
    board("crown", {-hw - 0.032f, H + 0.021f, -hd}, {hw + 0.032f, H + 0.05f, hd + 0.028f}, 1, 0.011f);
  }
  const int drawers = b.p.I("drawers"), doors = b.p.I("doors");
  const bool bar = b.p.S("handle") == "bar";
  float y = foot + 0.003f;
  const float dh = 0.19f;
  for (int i = 0; i < drawers; ++i) {
    const float out = b.wear > 0.3f && b.rng.Chance(0.3f) ? b.rng.Range(0.01f, 0.05f) : 0.0f;
    board("drawers", {-hw + 0.003f, y, front + out}, {hw - 0.003f, y + dh - 0.004f, hd + out}, 1, 0.004f);
    board("drawers", {-hw + 0.035f, y + 0.03f, hd + out - 0.002f}, {hw - 0.035f, y + dh - 0.034f, hd + out + 0.006f}, 1, 0.005f);
    for (const float x : W > 0.8f ? std::vector<float>{-W * 0.25f, W * 0.25f} : std::vector<float>{0.0f}) {
      With m(a, Move({x, y + dh * 0.5f, hd + out + 0.005f}));
      if (bar)
        AddBarHandle(a, "handles", brass, 0.11f, false);
      else
        AddKnob(a, "handles", brass, 0.015f);
    }
    y += dh;
  }
  const float doorH = H - y - 0.003f, dw = (W - 0.006f) / (float)doors;
  const float open = b.p.F("open") * 105.0f;
  if (open > 1.0f) { // rail and a shelf inside
    board("carcass", {-hw + t, H - 0.32f, -hd + 0.01f}, {hw - t, H - 0.30f, front - 0.02f}, 1);
    With m(a, Move({-hw + t, H - 0.38f, 0}) * Turn(-90, Z));
    a.Begin("rail", S(Mat::Metal, DefaultColor(Mat::Metal)));
    a.Cylinder({0, 0, 0}, 0.012f, W - 2.0f * t, 14);
  }
  for (int i = 0; i < doors; ++i) {
    const bool right = doors == 1 ? false : i % 2 == 1; // hinge side
    const float x0 = -hw + 0.003f + dw * (float)i, w = dw - 0.003f;
    const float angle = (open > 1.0f ? open * b.rng.Range(0.7f, 1.05f) : 0.0f);
    // Mirrored leaves pivot on their right edge.
    const mat4 m = right ? Move({x0 + w, y, hd}) * Turn(angle, Y) * Move({-w, 0, 0}) : Move({x0, y, hd}) * Turn(-angle, Y);
    With placed(a, m);
    AddLeaf(b, "doors", b.p.S("door_style"), w, doorH, leaf, wood);
    if (b.p.B("mirror") && i == 0 && b.p.S("door_style") != "louver") {
      a.Begin("mirror", S(Mat::Chrome, {0.66f, 0.70f, 0.72f}, 0.4f));
      a.RoundedBox({w * 0.24f, doorH * 0.36f, -0.002f}, {w * 0.76f, doorH * 0.90f, 0.004f}, 0.002f, 1);
    }
    With h(a, Move({right ? 0.045f : w - 0.045f, doorH * 0.48f, 0}));
    if (bar)
      AddBarHandle(a, "handles", brass, 0.16f, true);
    else
      AddKnob(a, "handles", brass, 0.016f);
  }
  Stain(b, {{"doors", "front"}, {"sides", "left"}, {"sides", "right"}, {"drawers", "front"}}, 0.18f);
}

void BuildCabinet(Build &b) {
  Assembly &a = b.a;
  const float W = b.p.F("width"), H = b.p.F("height"), D = b.p.F("depth"), t = 0.012f, hw = W * 0.5f, hd = D * 0.5f;
  const Surface paint = S(MatOf(b.p.S("material")), b.p.C("color"));
  const float foot = 0.075f, leaf = 0.018f, front = hd - leaf;
  const auto sheet = [&](const char *part, vec3 lo, vec3 hi, float bevel = 0.002f) {
    a.Begin(part, Vary(paint, b.rng, 0.008f));
    a.RoundedBox(lo, hi, bevel, 2);
  };
  sheet("body", {-hw, foot, -hd}, {-hw + t, H, front});
  sheet("body", {hw - t, foot, -hd}, {hw, H, front});
  sheet("body", {-hw, H - t, -hd}, {hw, H, hd});
  sheet("body", {-hw, foot, -hd}, {hw, foot + t, front});
  sheet("body", {-hw + t, foot, -hd}, {hw - t, H - t, -hd + 0.005f}, 0);
  Surface dark = S(Mat::PaintedMetal, {0.14f, 0.15f, 0.16f});
  a.Begin("plinth", dark);
  a.RoundedBox({-hw + 0.02f, 0, -hd + 0.02f}, {hw - 0.02f, foot, hd - 0.045f}, 0.003f, 1);
  const int cols = b.p.I("doors"), rows = b.p.I("tiers");
  const float cw = W / (float)cols, rh = (H - foot - t) / (float)rows;
  for (int c = 1; c < cols; ++c)
    sheet("body", {-hw + cw * (float)c - t * 0.5f, foot + t, -hd}, {-hw + cw * (float)c + t * 0.5f, H - t, front});
  for (int r = 1; r < rows; ++r)
    sheet("body", {-hw + t, foot + rh * (float)r - t * 0.5f, -hd}, {hw - t, foot + rh * (float)r + t * 0.5f, front});
  const int total = cols * rows;
  std::vector<bool> isOpen((size_t)total, false);
  for (int i = 0, left = std::min(total, b.p.I("open_doors")); left > 0 && i < 200; ++i) {
    const size_t k = (size_t)b.rng.Int(0, total - 1);
    if (!isOpen[k])
      isOpen[k] = true, --left;
  }
  const int firstNumber = b.rng.Int(1, 60);
  std::vector<int> faces;
  for (int r = 0; r < rows; ++r)
    for (int c = 0; c < cols; ++c) {
      const int id = (rows - 1 - r) * cols + c;
      const float w = cw - 0.008f, h = rh - 0.008f;
      const float angle = isOpen[(size_t)id] ? b.rng.Range(35.0f, 110.0f) : b.wear > 0.4f && b.rng.Chance(0.2f) ? b.rng.Range(1.0f, 4.0f) : 0.0f;
      With m(a, Move({-hw + cw * (float)c + 0.004f, foot + rh * (float)r + 0.006f, hd}) * Turn(-angle, Y));
      a.Begin("doors", Vary(paint, b.rng, 0.012f));
      faces.push_back(a.ChartCount());
      a.RoundedBox({0, 0, -leaf}, {w, h, 0}, 0.0035f, 2);
      a.RoundedBox({w * 0.07f, h * 0.035f, -0.001f}, {w * 0.93f, h * 0.965f, 0.0035f}, 0.003f, 2); // pressed panel
      if (b.p.B("vents"))
        for (const float at : rows > 2 ? std::vector<float>{0.86f} : std::vector<float>{0.88f, 0.10f})
          for (int k = 0; k < 4; ++k) {
            With v(a, Move({w * 0.5f, h * at + 0.020f * (float)k, 0.0036f}) * Turn(28, X));
            a.Begin("vents", paint);
            a.RoundedBox({-w * 0.24f, -0.006f, -0.006f}, {w * 0.24f, 0.007f, 0.004f}, 0.002f, 1);
          }
      {
        With v(a, Move({w * 0.90f, h * 0.52f, 0.003f}));
        a.Begin("handles", S(Mat::Chrome, DefaultColor(Mat::Chrome), 1.8f));
        a.RoundedBox({-0.016f, -0.055f, 0}, {0.012f, 0.055f, 0.006f}, 0.003f, 2);
        a.RoundedBox({-0.008f, -0.020f, 0.005f}, {0.004f, 0.040f, 0.022f}, 0.004f, 2);
      }
      if (b.p.B("numbers")) {
        With v(a, Move({w * 0.5f, h * (rows > 2 ? 0.62f : 0.76f), 0.003f}));
        a.Begin("number_plates", S(Mat::Chrome, {0.70f, 0.70f, 0.68f}, 2.2f));
        const int plate = a.ChartCount();
        a.RoundedBox({-0.032f, -0.014f, 0}, {0.032f, 0.014f, 0.002f}, 0.001f, 1);
        PropDecal d;
        d.type = "text";
        d.text = std::to_string(firstNumber + id);
        a.AddDecalAt(plate, d, b.rng.Next(), {0.05f, 0.020f});
      }
    }
  static const char *const words[] = {"", "7A", "OSIS", "PMR", "", "VIII-C", "BASKET", ""};
  for (int i = 0; i < b.p.I("stickers"); ++i) {
    PropDecal d;
    d.type = "sticker";
    d.text = words[b.rng.Int(0, 7)];
    d.u = b.rng.Range(0.2f, 0.8f);
    d.v = b.rng.Range(0.25f, 0.7f);
    d.size = b.rng.Range(0.06f, 0.11f);
    d.rotation = b.rng.Signed(22);
    a.AddDecalAt(faces[(size_t)b.rng.Int(0, (int)faces.size() - 1)] + 6, d, b.rng.Next()); // the pressed panel's front
  }
  static const char *const types[] = {"rust", "drip", "stain"};
  Mark(b, {{"doors", "front"}, {"body", "left"}, {"body", "right"}}, 0.12f, types, 3, b.p.F("stains"));
}

// ---- Tables and chairs ------------------------------------------------------

void BuildTable(Build &b) {
  Assembly &a = b.a;
  const float W = b.p.F("width"), D = b.p.F("depth"), H = b.p.F("height"), t = b.p.F("top_thickness"), lt = b.p.F("leg_thickness"), hw = W * 0.5f, hd = D * 0.5f;
  const Mat mat = MatOf(b.p.S("material"));
  const Surface top = S(mat, b.p.C("color"), 1.0f, 1), frame = S(mat, b.p.C("leg_color"));
  const Leg style = LegOf(b.p.S("legs"));
  const bool round = b.p.S("top") == "round";
  if (round) {
    a.Begin("top", top);
    With m(a, mat4(glm::scale(mat4(1.0f), {1, 1, D / W})));
    a.Cylinder({0, H - t, 0}, hw, t, 56, std::min(0.008f, t * 0.35f));
  } else {
    const int n = b.p.I("planks");
    for (int i = 0; i < n; ++i) {
      const float z0 = -hd + D * (float)i / (float)n, z1 = -hd + D * (float)(i + 1) / (float)n;
      const float gap = n > 1 ? 0.0006f + 0.0012f * b.wear : 0.0f, drop = n > 1 ? b.rng.Range(0, 0.0012f + 0.002f * b.wear) : 0.0f;
      a.Begin("top", Vary(top, b.rng, mat == Mat::Wood ? 0.07f : 0.01f));
      a.RoundedBox({-hw + b.rng.Range(0, 0.002f), H - t - drop, z0 + (i ? gap : 0)}, {hw - b.rng.Range(0, 0.002f), H - drop, z1 - (i + 1 < n ? gap : 0)}, std::min(0.004f, t * 0.3f), 2);
    }
  }
  const float in = round ? 0.30f : 0.0f;
  const float lx = (hw - 0.035f - lt * 0.5f) * (1.0f - in), lz = (hd - 0.035f - lt * 0.5f) * (1.0f - in), legH = H - t;
  for (const float x : {-1.0f, 1.0f})
    for (const float z : {-1.0f, 1.0f}) {
      With m(a, Move({x * lx, 0, z * lz}));
      AddLeg(a, "legs", style, legH, lt, Vary(frame, b.rng, 0.04f));
    }
  const float ah = std::min(0.095f, H * 0.14f), ay = legH - ah, at = 0.020f;
  const Surface apron = style == Leg::Metal ? S(Mat::PaintedMetal, {0.16f, 0.17f, 0.18f}) : frame;
  const bool drawer = b.p.B("drawer") && !round && W > 0.6f;
  const auto rail = [&](vec3 lo, vec3 hi) {
    a.Begin("apron", Vary(apron, b.rng, 0.03f));
    a.RoundedBox(lo, hi, 0.0025f, 2);
  };
  const float half = lt * 0.5f - 0.002f;
  if (!drawer)
    rail({-lx + half, ay, lz - at * 0.5f}, {lx - half, legH, lz + at * 0.5f});
  else {
    const float dw = std::min(0.5f, W * 0.42f);
    rail({-lx + half, ay, lz - at * 0.5f}, {-dw * 0.5f, legH, lz + at * 0.5f});
    rail({dw * 0.5f, ay, lz - at * 0.5f}, {lx - half, legH, lz + at * 0.5f});
    const float out = b.rng.Chance(0.3f) ? b.rng.Range(0.01f, 0.07f) : 0.0f;
    a.Begin("drawer", Vary(top, b.rng, 0.04f));
    a.RoundedBox({-dw * 0.5f + 0.003f, ay + 0.002f, lz - at * 0.5f + out}, {dw * 0.5f - 0.003f, legH - 0.004f, lz + at * 0.5f + 0.006f + out}, 0.004f, 2);
    a.RoundedBox({-dw * 0.5f + 0.012f, ay + 0.008f, -lz * 0.4f}, {dw * 0.5f - 0.012f, legH - 0.012f, lz - at * 0.5f + out + 0.001f}, 0.002f, 1);
    With m(a, Move({0, ay + ah * 0.5f, lz + at * 0.5f + 0.006f + out}));
    AddKnob(a, "knob", S(Mat::Metal, {0.55f, 0.47f, 0.31f}), 0.014f);
  }
  rail({-lx + half, ay, -lz - at * 0.5f}, {lx - half, legH, -lz + at * 0.5f});
  rail({-lx - at * 0.5f, ay, -lz + half}, {-lx + at * 0.5f, legH, lz - half});
  rail({lx - at * 0.5f, ay, -lz + half}, {lx + at * 0.5f, legH, lz - half});
  if (b.p.B("stretcher")) {
    const float y = H * 0.18f;
    for (const float x : {-1.0f, 1.0f})
      rail({x * lx - 0.014f, y, -lz + half * 0.6f}, {x * lx + 0.014f, y + 0.04f, lz - half * 0.6f});
    rail({-lx + 0.012f, y + 0.006f, -0.02f}, {lx - 0.012f, y + 0.034f, 0.02f});
  }
  Stain(b, {{"top", "top"}, {"top", "top"}, {"top", "front"}}, 0.16f);
}

void AddChair(Build &b, float W, float D, float SH, float BH, const std::string &back, Leg leg, float recline, const Surface &wood, const std::string &prefix = "") {
  Assembly &a = b.a;
  const float hw = W * 0.5f, hd = D * 0.5f, t = 0.030f, post = 0.034f;
  const bool metal = leg == Leg::Metal;
  Surface seat = Vary(wood, b.rng, 0.04f);
  seat.grain = 2;
  a.Begin(prefix + "seat", seat);
  // Dished seat, narrower at the back.
  a.warp = [=](const vec3 &p) {
    const float u = p.x / hw, v = p.z / hd;
    const float dish = std::max(0.0f, 1.0f - u * u) * std::max(0.0f, 1.0f - v * v);
    return vec3(p.x * (1.0f - 0.06f * (0.5f - 0.5f * v)), p.y - 0.010f * dish - 0.006f * std::max(0.0f, v - 0.6f), p.z);
  };
  a.RoundedBox({-hw, SH - t, -hd}, {hw, SH, hd}, 0.011f, 3, {8, 1, 8});
  a.warp = nullptr;
  const float lx = hw - 0.030f, lz = hd - 0.032f;
  for (const float x : {-1.0f, 1.0f})
    for (const float z : {-1.0f, 1.0f}) {
      With m(a, Move({x * lx * (z < 0 ? 0.95f : 1.0f), SH - t + 0.004f, z * lz}) * Turn(z * 4.0f, X) * Turn(x * -3.0f, Z) * Move({0, -(SH - t + 0.006f), 0}));
      AddLeg(a, prefix + "legs", leg, SH - t + 0.006f, metal ? 0.062f : 0.040f, Vary(wood, b.rng, 0.04f));
    }
  const Surface bars = metal ? S(Mat::PaintedMetal, {0.16f, 0.17f, 0.18f}) : wood;
  if (!metal)
    for (const float x : {-1.0f, 1.0f}) {
      a.Begin(prefix + "rungs", Vary(bars, b.rng, 0.04f));
      a.RoundedBox({x * lx - 0.009f, SH * 0.34f, -lz}, {x * lx + 0.009f, SH * 0.34f + 0.026f, lz}, 0.004f, 2);
    }
  if (BH < 0.1f)
    return;
  With m(a, Move({0, SH - 0.02f, -lz}) * Turn(-recline, X));
  const float top = BH + 0.02f, curve = 0.022f;
  const auto bow = [=](const vec3 &p) { const float u = p.x / lx; return p + vec3(0, 0, -curve * std::max(0.0f, 1.0f - u * u)); };
  for (const float x : {-1.0f, 1.0f}) {
    Surface s = Vary(bars, b.rng, 0.04f);
    s.grain = 2;
    a.Begin(prefix + "back", s);
    if (metal)
      a.Cylinder({x * lx * 0.95f, 0, 0}, 0.011f, top * 0.94f, 12, 0.003f);
    else
      a.BoxAt({x * lx * 0.95f, 0, 0}, {post, top, post * 0.8f}, 0.008f, 3);
  }
  a.warp = bow;
  const auto slat = [&](float y0, float y1, float th) {
    Surface s = Vary(wood, b.rng, 0.05f);
    s.grain = 1;
    a.Begin(prefix + "back", s);
    a.RoundedBox({-lx * 0.95f + (metal ? -0.005f : post * 0.4f), y0, -th * 0.5f}, {lx * 0.95f - (metal ? -0.005f : post * 0.4f), y1, th * 0.5f}, std::min(0.006f, th * 0.4f), 2, {10, 1, 1});
  };
  if (back == "panel") {
    slat(top * 0.38f, top * 0.94f, 0.014f);
  } else if (back == "bars") {
    slat(top * 0.80f, top * 0.97f, 0.022f);
    slat(top * 0.16f, top * 0.25f, 0.018f);
    for (int i = -2; i <= 2; ++i) {
      a.Begin(prefix + "back", Vary(wood, b.rng, 0.05f));
      a.Cylinder({(float)i * lx * 0.34f, top * 0.24f, 0}, 0.0075f, top * 0.57f, 12);
    }
  } else {
    const int n = BH > 0.5f ? 4 : 3;
    for (int i = 0; i < n; ++i) {
      const float y = top * (0.28f + 0.68f * (float)i / (float)n);
      slat(y, y + top * 0.13f, 0.014f);
    }
  }
  a.warp = nullptr;
}

void BuildChair(Build &b) {
  const Surface wood = S(MatOf(b.p.S("material")), b.p.C("color"));
  const float W = b.p.F("width"), D = b.p.F("depth"), SH = b.p.F("seat_height");
  AddChair(b, W, D, SH, b.p.F("back_height"), b.p.S("back"), LegOf(b.p.S("legs")), b.p.F("recline"), wood);
  if (b.p.B("cushion")) {
    b.a.Begin("cushion", S(Mat::Fabric, b.p.C("cushion_color")));
    With m(b.a, Move({b.rng.Signed(0.01f), SH - 0.006f, 0.01f}) * Turn(b.rng.Signed(4), Y));
    b.a.Cushion({-W * 0.44f, 0, -D * 0.42f}, {W * 0.44f, 0.045f, D * 0.42f}, 0.55f);
  }
  Stain(b, {{"seat", "top"}, {"back", "front"}}, 0.09f);
}

void BuildSchoolDesk(Build &b) {
  Assembly &a = b.a;
  const float W = b.p.F("width"), D = b.p.F("depth"), H = b.p.F("height"), hw = W * 0.5f, hd = D * 0.5f, t = 0.022f;
  const bool metal = b.p.S("frame") == "metal", chair = b.p.B("chair");
  const Surface wood = S(Mat::Wood, b.p.C("color"), 0.85f, 1), frame = S(Mat::PaintedMetal, b.p.C("frame_color"));
  With desk(a, Move({0, 0, chair ? -0.28f : 0.0f}));
  a.Begin("top", wood);
  const int topChart = a.ChartCount() + 4;
  a.RoundedBox({-hw, H - t, -hd}, {hw, H, hd}, 0.006f, 3);
  a.Begin("edge_band", S(Mat::Rubber, {0.17f, 0.14f, 0.11f}));
  a.RoundedBox({-hw - 0.002f, H - t + 0.003f, -hd - 0.002f}, {hw + 0.002f, H - 0.004f, hd + 0.002f}, 0.002f, 1, glm::ivec3(1), Face::Front | Face::Back | Face::Left | Face::Right);
  const float lx = hw - 0.055f, lz = hd - 0.05f;
  if (metal) {
    for (const float x : {-1.0f, 1.0f}) // one bent tube per side, with a floor runner
      AddPipe(a, "frame", frame, {{x * lx, H - t - 0.012f, -lz}, {x * lx, 0.03f, -lz}, {x * lx, 0.03f, lz + 0.02f}, {x * lx, 0.03f + 0.001f, lz + 0.03f}}, 0.0135f, 0.05f, 14);
    for (const float x : {-1.0f, 1.0f})
      AddPipe(a, "frame", frame, {{x * lx, 0.03f, lz - 0.02f}, {x * lx, H - t - 0.012f, lz - 0.02f}}, 0.0125f, 0.0f, 14);
    AddPipe(a, "frame", frame, {{-lx, 0.30f, -lz}, {lx, 0.30f, -lz}}, 0.011f, 0, 12);
    for (const float z : {-lz, lz - 0.02f})
      AddPipe(a, "frame", frame, {{-lx, H - t - 0.014f, z}, {lx, H - t - 0.014f, z}}, 0.011f, 0, 12);
    for (const float x : {-1.0f, 1.0f})
      for (const float z : {-lz + 0.02f, lz}) {
        a.Begin("feet", S(Mat::Rubber, vec3(0.09f)));
        a.BoxAt({x * lx, 0, z}, {0.034f, 0.022f, 0.05f}, 0.006f, 2);
      }
  } else {
    for (const float x : {-1.0f, 1.0f})
      for (const float z : {-1.0f, 1.0f}) {
        With m(a, Move({x * lx, 0, z * lz}));
        AddLeg(a, "frame", Leg::Square, H - t, 0.046f, Vary(wood, b.rng, 0.05f));
      }
    for (const float z : {-1.0f, 1.0f}) {
      a.Begin("frame", Vary(wood, b.rng, 0.05f));
      a.RoundedBox({-lx, H - t - (z < 0 ? 0.07f : 0.03f), z * lz - 0.01f}, {lx, H - t, z * lz + 0.01f}, 0.003f, 2);
    }
    for (const float x : {-1.0f, 1.0f}) {
      a.Begin("frame", Vary(wood, b.rng, 0.05f));
      a.RoundedBox({x * lx - 0.01f, 0.14f, -lz}, {x * lx + 0.01f, 0.18f, lz}, 0.003f, 2);
      a.RoundedBox({x * lx - 0.01f, H - t - 0.07f, -lz}, {x * lx + 0.01f, H - t, lz}, 0.003f, 2);
    }
  }
  if (b.p.B("tray")) {
    Surface s = Vary(wood, b.rng, 0.05f);
    a.Begin("tray", s);
    const float y = H - t - 0.15f;
    a.RoundedBox({-lx + 0.014f, y, -lz}, {lx - 0.014f, y + 0.010f, lz - 0.03f}, 0.002f, 1);
    a.RoundedBox({-lx + 0.014f, y, -lz}, {lx - 0.014f, H - t, -lz + 0.010f}, 0.002f, 1);
    for (const float x : {-1.0f, 1.0f})
      a.RoundedBox({x * (lx - 0.019f) - 0.005f, y, -lz}, {x * (lx - 0.019f) + 0.005f, H - t, lz - 0.04f}, 0.002f, 1);
    if (b.rng.Chance(0.55f)) {
      With m(a, Move({b.rng.Signed(W * 0.14f), y + 0.010f, lz - 0.16f}));
      AddBookPile(a, b.rng, b.rng.Int(1, 3), 0.20f, 0.4f, "textbook", BookTitles(), "books", "pages", 0.10f, 1.0f, 14.0f);
    }
  }
  static const char *const words[] = {"Budi + Ani", "7A", "TOLONG", "jgn duduk sini", "1998", "PR Mtk!!", "x", "Dia ada di belakang", "SMP 3", ":)", "bosan", "Rina"};
  static const char *const inks[] = {"#1E2A55", "#242424", "#7A1F1C", "#3A3A3A"};
  for (int i = 0; i < b.p.I("graffiti"); ++i) {
    PropDecal d;
    d.type = "text";
    d.text = words[b.rng.Int(0, 11)];
    d.color = inks[b.rng.Int(0, 3)];
    d.u = b.rng.Range(0.15f, 0.85f);
    d.v = b.rng.Range(0.15f, 0.85f);
    d.size = std::clamp(0.012f * (float)d.text.size(), 0.02f, 0.13f) * b.rng.Range(0.8f, 1.5f);
    d.rotation = b.rng.Signed(28);
    d.opacity = b.rng.Range(0.5f, 0.9f);
    a.AddDecalAt(topChart, d, b.rng.Next());
  }
  Stain(b, {{"top", "top"}, {"top", "top"}, {"top", "front"}}, 0.10f);
  if (chair) {
    const float off = b.p.F("chair_offset");
    With m(a, Move({b.rng.Signed(0.06f) * off, 0, hd + 0.16f + 0.24f * off}) * Turn(180.0f + b.rng.Signed(28.0f) * off, Y));
    AddChair(b, 0.40f, 0.38f, 0.43f, 0.40f, "panel", metal ? Leg::Metal : Leg::Square, 8.0f, wood, "chair_");
  }
}

void BuildBed(Build &b) {
  Assembly &a = b.a;
  const float W = b.p.F("width"), L = b.p.F("length"), H = b.p.F("height"), HB = b.p.F("headboard"), hw = W * 0.5f, hl = L * 0.5f, messy = b.p.F("messy");
  const bool metal = b.p.S("frame") == "metal";
  const float mt = std::min(0.18f, H * 0.42f), base = H - mt;
  const Surface frame = metal ? S(Mat::PaintedMetal, b.p.C("color")) : S(Mat::Wood, b.p.C("color"));
  if (metal) {
    for (const float end : {-1.0f, 1.0f}) {
      const float top = H + (end < 0 ? HB : HB * 0.45f), z = end * (hl + 0.02f);
      AddPipe(a, "frame", frame, {{-hw, 0.02f, z}, {-hw, top, z}, {hw, top, z}, {hw, 0.02f, z}}, 0.017f, 0.10f, 16);
      if (top > H + 0.1f) {
        AddPipe(a, "frame", frame, {{-hw, H - 0.02f, z}, {hw, H - 0.02f, z}}, 0.012f, 0, 12);
        for (int i = 1; i <= 5; ++i) {
          const float x = -hw + W * (float)i / 6.0f;
          AddPipe(a, "frame", frame, {{x, H - 0.02f, z}, {x, top - 0.004f, z}}, 0.007f, 0, 10);
        }
      }
      for (const float x : {-1.0f, 1.0f}) {
        a.Begin("feet", S(Mat::Rubber, vec3(0.10f)));
        a.Cylinder({x * hw, 0, z}, 0.022f, 0.035f, 16, 0.004f);
      }
    }
  } else {
    for (const float end : {-1.0f, 1.0f}) {
      const float top = H + (end < 0 ? HB : 0.06f), z = end * (hl + 0.022f);
      for (const float x : {-1.0f, 1.0f}) {
        With m(a, Move({x * (hw - 0.01f), 0, z}));
        AddLeg(a, "frame", Leg::Square, top + 0.03f, 0.062f, Vary(frame, b.rng, 0.04f));
      }
      Surface s = Vary(frame, b.rng, 0.04f);
      s.grain = 1;
      a.Begin("headboard", s);
      a.RoundedBox({-hw + 0.02f, base - 0.10f, z - 0.014f}, {hw - 0.02f, top, z + 0.014f}, 0.006f, 2);
      if (end < 0 && HB > 0.2f)
        a.RoundedBox({-hw + 0.10f, H + 0.08f, z + 0.010f}, {hw - 0.10f, top - 0.07f, z + 0.021f}, 0.008f, 2);
    }
  }
  for (const float x : {-1.0f, 1.0f}) {
    a.Begin("rails", Vary(frame, b.rng, 0.03f));
    a.RoundedBox({x * hw - 0.016f, base - 0.10f, -hl}, {x * hw + 0.016f, base + (metal ? -0.02f : 0.02f), hl}, 0.004f, 2);
  }
  a.Begin("slats", S(metal ? Mat::Metal : Mat::Wood, metal ? vec3(0.38f) : vec3(0.60f, 0.45f, 0.29f)));
  a.RoundedBox({-hw, base - 0.035f, -hl}, {hw, base - 0.010f, hl}, 0.002f, 1);
  const uint32_t seed = b.rng.Next();
  const Surface sheet = S(Mat::Fabric, b.p.C("sheet_color"), 1.0f, 0);
  a.Begin("mattress", sheet);
  a.warp = [=](const vec3 &p) { return p + vec3(0, 0.008f * (Noise(vec3(p.x * 3, 0, p.z * 3), seed) - 0.5f) * (p.y > base + mt * 0.5f ? 1.0f : 0.0f), 0); };
  a.RoundedBox({-hw + 0.014f, base - 0.008f, -hl + 0.005f}, {hw - 0.014f, H, hl - 0.005f}, 0.045f, 4, {10, 2, 18});
  a.warp = nullptr;
  const int pillows = b.p.I("pillows");
  for (int i = 0; i < pillows; ++i) {
    Surface s = Vary(sheet, b.rng, 0.04f);
    s.color = glm::min(s.color * 1.05f, vec3(1.0f));
    a.Begin("pillow", s);
    const float pw = pillows == 1 ? std::min(0.60f, W * 0.68f) : W * 0.46f, x = pillows == 1 ? 0.0f : ((float)i - 0.5f) * W * 0.49f;
    With m(a, Move({x + b.rng.Signed(0.05f) * messy, H - 0.012f, -hl + 0.27f}) * Turn(b.rng.Signed(3.0f + 18.0f * messy), Y) * Turn(-3, X));
    a.Cushion({-pw * 0.5f, 0, -0.20f}, {pw * 0.5f, 0.125f, 0.20f}, 0.75f);
  }
  if (b.p.B("blanket")) {
    const float from = -hl + glm::mix(0.56f, 0.95f, messy), drop = H - b.rng.Range(0.20f, 0.28f);
    a.Begin("blanket", S(Mat::Fabric, b.p.C("blanket_color"), 1.0f, 0));
    const uint32_t s = b.rng.Next();
    a.warp = [=](const vec3 &p) {
      const float top = Smooth(drop, H, p.y);
      const float n = Fbm(vec3(p.x * 2.6f, 0.0f, p.z * 2.2f), 3, s) - 0.35f, fold = Noise(vec3(p.x * 9.0f + 4.0f * n, 1.0f, p.z * 4.0f), s + 3u) - 0.4f;
      vec3 q = p;
      q.y += top * ((0.030f + 0.060f * messy) * std::max(0.0f, n) + (0.008f + 0.022f * messy) * std::max(0.0f, fold));
      const float side = 1.0f - top;
      q.x += side * (p.x > 0 ? 1.0f : -1.0f) * 0.020f * (1.0f + std::sin(p.z * 19.0f + 5.0f * n));
      q.y += side * 0.05f * messy * (Noise(vec3(p.z * 2.2f, p.x > 0 ? 0.0f : 7.0f, 0), s + 7u) - 0.3f);
      q.z += (p.z < from + 0.25f ? 1.0f : 0.0f) * messy * 0.24f * (Noise(vec3(p.x * 2.4f, 0, 0), s + 11u) - 0.5f);
      return q;
    };
    a.RoundedBox({-hw - 0.012f, drop, from}, {hw + 0.012f, H + 0.016f, hl + 0.004f}, 0.03f, 4, {26, 5, 34});
    a.warp = nullptr;
  }
  Stain(b, {{"mattress", "top"}, {"blanket", "top"}, {"blanket", "right"}, {"mattress", "left"}}, 0.22f);
}

// ---- Small props ------------------------------------------------------------

void BuildVase(Build &b) {
  Assembly &a = b.a;
  const float h = b.p.F("height"), r = b.p.F("radius");
  const std::string shape = b.p.S("shape");
  AddVase(a, "body", S(Mat::Ceramic, b.p.C("color"), 1.4f), shape, h, r, 40);
  if (b.p.B("bands")) { // a slightly raised painted stripe
    const auto profile = Smoothed(VaseProfile(shape, h, r), 3);
    const vec3 c = b.p.C("color");
    a.Begin("bands", S(Mat::Ceramic, Lum(c) > 0.5f ? c * 0.45f : glm::mix(c, vec3(0.93f, 0.89f, 0.78f), 0.75f), 1.4f));
    for (const vec2 range : {vec2(0.40f, 0.47f), vec2(0.60f, 0.63f)}) {
      std::vector<vec2> strip;
      for (const vec2 &p : profile)
        if (p.y >= h * range.x - h * 0.03f && p.y <= h * range.y + h * 0.03f)
          strip.push_back(p + vec2(r * 0.006f, 0));
      if (strip.size() >= 2)
        a.Lathe(strip, 40, false, false);
    }
  }
  const int flowers = b.p.I("flowers");
  const bool dead = b.p.B("withered");
  const vec3 petal = dead ? glm::mix(b.p.C("flower_color"), vec3(0.33f, 0.24f, 0.15f), 0.72f) : b.p.C("flower_color");
  const float neck = VaseProfile(shape, h, r).back().x * 0.7f;
  for (int i = 0; i < flowers; ++i) {
    const float an = 2.0f * kPi * ((float)i + b.rng()) / (float)flowers, lean = b.rng.Range(0.15f, dead ? 1.2f : 0.7f), len = h * b.rng.Range(0.75f, 1.25f);
    const vec3 dir(std::cos(an), 0, std::sin(an));
    std::vector<vec3> stem;
    for (int k = 0; k <= 6; ++k) {
      const float t = (float)k / 6.0f;
      stem.push_back(vec3(0, h * 0.45f + (len + h * 0.5f) * (t - (dead ? 0.35f * t * t * lean : 0.10f * t * t * lean)), 0) + dir * (neck * std::min(1.0f, t * 2.0f) * 0.7f + lean * len * 0.55f * t * t));
    }
    a.Begin("stems", S(Mat::Foliage, dead ? vec3(0.35f, 0.29f, 0.17f) : vec3(0.27f, 0.40f, 0.17f)));
    a.Tube(stem, 0.0022f + 0.004f * h, 6, false, 0.0016f + 0.002f * h);
    const vec3 tip = stem.back();
    const float fr = h * b.rng.Range(0.07f, 0.11f);
    Surface p = Vary(S(Mat::Fabric, petal), b.rng, 0.08f);
    a.Begin("flowers", p);
    for (int k = 0; k < 5; ++k) {
      const float pa = 2.0f * kPi * (float)k / 5.0f + an;
      With m(a, Move(tip) * Turn(b.rng.Signed(12) + lean * 30.0f, vec3(dir.z, 0, -dir.x)) * Turn(glm::degrees(pa), Y) * Turn(dead ? -40.0f : 22.0f, Z));
      a.Blob({fr * 0.75f, 0, 0}, {fr * 0.72f, fr * 0.16f, fr * 0.50f}, 0.12f, b.rng.Next(), 4);
    }
    a.Begin("flowers", S(Mat::Fabric, dead ? vec3(0.28f, 0.20f, 0.10f) : vec3(0.86f, 0.67f, 0.22f)));
    a.Blob(tip, vec3(fr * 0.30f), 0.2f, b.rng.Next(), 4);
  }
  Stain(b, {{"body", "front"}, {"body", "right"}}, h * 0.3f);
  Crack(b, {{"body", "front"}}, h * 0.5f);
}

void BuildCup(Build &b) {
  Assembly &a = b.a;
  const float h = b.p.F("height"), r = b.p.F("radius");
  const std::string style = b.p.S("style");
  const Surface s = S(MatOf(b.p.S("material")), b.p.C("color"));
  a.Begin("body", s);
  std::vector<vec2> p;
  if (style == "bowl")
    p = Smoothed(VaseProfile("bowl", h * 0.7f, r * 1.6f), 3);
  else if (style == "tumbler")
    p = {{r * 0.76f, 0}, {r * 0.78f, 0.0015f}, {r * 0.80f, h * 0.06f}, {r, h}};
  else
    p = {{r * 0.84f, 0}, {r * 0.86f, 0.002f}, {r * 0.93f, h * 0.05f}, {r, h * 0.12f}, {r, h * 0.5f}, {r, h}};
  AddHollow(a, p, 0.0032f, h * 0.07f, 40);
  const float top = p.back().y;
  if (style == "mug") {
    std::vector<vec3> path;
    for (int i = 0; i <= 12; ++i) {
      const float an = -kPi * 0.5f + kPi * (float)i / 12.0f;
      path.push_back({r * 0.97f + r * 0.72f * std::pow(std::max(0.0f, std::cos(an)), 0.75f), h * 0.5f + h * 0.32f * std::sin(an), 0});
    }
    a.Begin("handle", s);
    a.Tube(path, r * 0.13f, 12, false);
  }
  if (b.p.B("liquid")) {
    float lr = r - 0.0034f;
    for (const vec2 &q : p)
      if (q.y < top * 0.82f)
        lr = q.x - 0.0031f;
    Surface w = S(Mat::Water, b.p.C("liquid_color"));
    a.Begin("liquid", w);
    a.Lathe({{lr, top * 0.80f}, {0.0005f, top * 0.80f}}, 36, false, false);
  }
  Stain(b, {{"body", "front"}, {"body", "left"}}, h * 0.5f);
}

void BuildTrashBin(Build &b) {
  Assembly &a = b.a;
  const float h = b.p.F("height"), r = b.p.F("radius"), pw = b.p.S("style") == "square" ? 7.0f : 2.0f;
  const Surface s = S(MatOf(b.p.S("material")), b.p.C("color"));
  const auto ring = [&](float k, float y) { return Ring{y, r * k, r * k * (pw > 3 ? 0.8f : 1.0f), 0, 0, pw}; };
  a.Begin("body", s);
  a.Loft({ring(0.74f, 0), ring(0.76f, 0.006f), ring(0.78f, h * 0.04f), ring(0.86f, h * 0.46f), ring(0.875f, h * 0.47f), ring(0.875f, h * 0.50f), ring(0.87f, h * 0.51f), ring(0.95f, h * 0.93f), ring(0.95f, h * 0.935f), ring(1.0f, h * 0.94f), ring(1.01f, h * 0.955f), ring(1.01f, h * 0.985f), ring(0.985f, h), ring(0.935f, h), ring(0.925f, h * 0.985f), ring(0.85f, h * 0.5f), ring(0.74f, 0.012f), ring(0.003f, 0.012f)}, 44, true, false);
  const std::string lid = b.p.S("lid");
  const float fill = b.p.F("fill");
  if (lid != "closed" && fill > 0.03f) {
    const float level = h * glm::mix(0.25f, 0.95f, fill), lr = r * glm::mix(0.78f, 0.90f, fill);
    a.Begin("trash", S(Mat::Paper, {0.42f, 0.39f, 0.34f}));
    a.Blob({0, level - r * 0.35f, 0}, {lr * 0.95f, r * 0.42f, lr * (pw > 3 ? 0.76f : 0.95f)}, 0.5f, b.rng.Next(), 14);
    const int n = 4 + (int)(7 * fill);
    for (int i = 0; i < n; ++i) {
      const float an = b.rng.Range(0, 2 * kPi), d = lr * 0.68f * std::sqrt(b.rng());
      AddPaperBall(a, b.rng, "trash", {std::cos(an) * d, level + b.rng.Range(-0.01f, 0.03f), std::sin(an) * d * (pw > 3 ? 0.8f : 1.0f)}, b.rng.Range(0.024f, 0.042f));
    }
  }
  if (lid != "missing") {
    mat4 m = Move({0, h * 0.97f, 0});
    if (lid == "leaning")
      m = Move({r * 1.30f, r * 0.96f, r * 0.15f}) * Turn(-74.0f, Z) * Turn(b.rng.Signed(15), Y);
    With w(a, m);
    a.Begin("lid", s);
    a.Loft({ring(1.025f, 0), ring(1.045f, 0.004f), ring(1.045f, h * 0.045f), ring(1.02f, h * 0.06f), ring(0.80f, h * 0.10f), ring(0.35f, h * 0.125f), ring(0.003f, h * 0.13f)}, 44, true, false);
    a.Begin("lid_handle", Vary(s, b.rng, 0.02f));
    a.Tube({{-r * 0.32f, h * 0.115f, 0}, {-r * 0.28f, h * 0.17f, 0}, {-r * 0.12f, h * 0.20f, 0}, {r * 0.12f, h * 0.20f, 0}, {r * 0.28f, h * 0.17f, 0}, {r * 0.32f, h * 0.115f, 0}}, r * 0.05f, 10, false);
  }
  if (!b.p.S("label").empty()) {
    PropDecal d;
    d.type = "label";
    d.part = "body";
    d.text = b.p.S("label");
    d.v = 0.62f; // the skin also covers the inside, so this is the outer half
    d.size = r * 1.05f;
    d.rotation = b.rng.Signed(3);
    a.AddDecal(d, b.rng.Next());
  }
  Stain(b, {{"body", "front"}, {"body", "left"}, {"body", "right"}}, 0.10f, true);
}

// ---- Boxes and barrels ------------------------------------------------------

void AddNail(Assembly &a, const vec3 &at, const vec3 &normal) {
  const mat4 m = Move(at) * (std::abs(normal.z) > 0.5f ? Turn(normal.z > 0 ? 90.0f : -90.0f, X) : std::abs(normal.x) > 0.5f ? Turn(normal.x > 0 ? -90.0f : 90.0f, Z) : mat4(1.0f));
  With w(a, m);
  a.Begin("nails", S(Mat::Metal, {0.33f, 0.32f, 0.31f}));
  a.Lathe({{0.0050f, -0.001f}, {0.0048f, 0.0012f}, {0.0005f, 0.0018f}}, 8, false, false);
}

void BuildCrate(Build &b) {
  Assembly &a = b.a;
  const vec3 size(b.p.F("width"), b.p.F("height"), b.p.F("depth"));
  const Surface wood = S(MatOf(b.p.S("material")), b.p.C("color"));
  const float t = 0.016f, post = std::min(0.07f, size.x * 0.12f), raise = 0.014f;
  const int planks = b.p.I("planks");
  const vec3 h = size * 0.5f - vec3(raise, 0, raise);
  const auto board = [&](const char *part, vec3 lo, vec3 hi, int grain, float bevel = 0.0035f) {
    Surface s = Vary(wood, b.rng, 0.09f);
    s.grain = grain;
    a.Begin(part, s);
    a.RoundedBox(lo, hi, bevel, 2);
  };
  std::vector<int> frontCharts;
  for (int side = 0; side < 4; ++side) { // each wall is built facing +Z
    const bool x = side % 2 == 1;
    const float w = (x ? h.z : h.x), d = (x ? h.x : h.z);
    With m(a, Turn(90.0f * (float)side, Y));
    const float y0 = 0.012f, y1 = size.y - 0.012f;
    for (int i = 0; i < planks; ++i) {
      const float g = 0.0015f + 0.0035f * b.wear * b.rng(), a0 = y0 + (y1 - y0) * (float)i / (float)planks, a1 = y0 + (y1 - y0) * (float)(i + 1) / (float)planks;
      if (side == 0)
        frontCharts.push_back(a.ChartCount());
      With tilt(a, Turn(b.rng.Signed(0.35f * b.wear), Z));
      board("planks", {-w + (x ? t : 0), a0 + g, d - t}, {w - (x ? t : 0), a1 - g, d - b.rng.Range(0, 0.002f)}, 1);
    }
    for (const float sx : {-1.0f, 1.0f})
      board("frame", {sx > 0 ? w - post + (x ? 0 : raise) : -w - (x ? 0 : raise), 0, d}, {sx > 0 ? w + (x ? 0 : raise) : -w + post - (x ? 0 : raise), size.y, d + raise}, 2);
    for (const float y : {0.0f, size.y - post})
      board("frame", {-w + post + 0.001f, y, d}, {w - post - 0.001f, y + post, d + raise}, 1);
    if (b.p.B("diagonal")) {
      const float dx = 2.0f * (w - post), dy = size.y - 2.0f * post, len = std::sqrt(dx * dx + dy * dy), an = glm::degrees(std::atan2(dy, dx));
      With dm(a, Move({0, size.y * 0.5f, d}) * Turn(side % 2 ? an : -an, Z));
      const float in = post * 0.5f * (dx / dy + dy / dx) * 0.5f + 0.006f;
      board("frame", {-len * 0.5f + in, -post * 0.45f, 0}, {len * 0.5f - in, post * 0.45f, raise * 0.85f}, 1);
    }
    for (const float sx : {-1.0f, 1.0f})
      for (int i = 0; i < planks; ++i)
        AddNail(a, {sx * (w - post * 0.5f) + b.rng.Signed(0.008f), y0 + (y1 - y0) * ((float)i + 0.5f) / (float)planks + b.rng.Signed(0.01f), d + raise}, Z);
  }
  board("bottom", {-h.x, 0.004f, -h.z}, {h.x, 0.018f, h.z}, 1);
  const std::string lid = b.p.S("lid");
  const auto cover = [&] {
    const int n = std::max(3, planks);
    for (int i = 0; i < n; ++i) {
      const float z0 = -size.z * 0.5f + size.z * (float)i / (float)n, z1 = -size.z * 0.5f + size.z * (float)(i + 1) / (float)n, g = 0.0015f + 0.003f * b.wear * b.rng();
      board("lid", {-size.x * 0.5f, 0, z0 + g}, {size.x * 0.5f, 0.016f, z1 - g}, 1);
    }
    for (const float x : {-1.0f, 1.0f})
      board("lid", {x * size.x * 0.34f - post * 0.5f, 0.0155f, -size.z * 0.5f + 0.01f}, {x * size.x * 0.34f + post * 0.5f, 0.030f, size.z * 0.5f - 0.01f}, 2);
  };
  if (lid == "closed") {
    With m(a, Move({0, size.y, 0}));
    cover();
  } else if (lid == "leaning") {
    With m(a, Move({size.x * 0.5f + 0.20f, size.x * 0.5f * std::sin(glm::radians(76.0f)) + 0.004f, 0}) * Turn(-76, Z));
    cover();
  }
  if (!b.p.S("label").empty()) {
    PropDecal d;
    d.type = "text";
    d.text = b.p.S("label");
    d.color = "#231F1C";
    d.opacity = 0.85f;
    const int c = frontCharts[frontCharts.size() / 2];
    a.AddDecalAt(c, d, b.rng.Next(), {size.x * 0.56f, size.y / (float)planks * 0.72f});
  }
  Stain(b, {{"planks", "front"}, {"planks", "left"}, {"planks", "right"}, {"lid", "top"}}, 0.14f);
}

void BuildBarrel(Build &b) {
  Assembly &a = b.a;
  const float H = b.p.F("height"), R = b.p.F("radius");
  const bool open = b.p.B("open_top");
  if (b.p.S("style") == "drum") {
    const Surface paint = S(Mat::PaintedMetal, b.p.C("color"));
    a.Begin("body", paint);
    std::vector<vec2> p = {{R * 0.95f, 0.012f}, {R * 0.96f, 0.0f}, {R + 0.004f, 0.0f}, {R + 0.005f, 0.010f}, {R, 0.016f}};
    for (const float y : {0.335f, 0.665f})
      for (int i = 0; i <= 6; ++i) {
        const float an = kPi * (float)i / 6.0f;
        p.push_back({R + 0.010f * std::sin(an), H * y - 0.014f * std::cos(an)});
      }
    for (const vec2 &q : {vec2(R, H - 0.016f), vec2(R + 0.005f, H - 0.010f), vec2(R + 0.004f, H), vec2(R * 0.975f, H), vec2(R * 0.965f, H - 0.016f)})
      p.push_back(q);
    a.Lathe(p, 48, true, false);
    a.Begin(open ? "inside" : "head", open ? S(Mat::Metal, {0.25f, 0.20f, 0.16f}) : paint);
    if (open)
      a.Lathe({{R * 0.965f, H - 0.016f}, {R * 0.965f, 0.03f}, {0.001f, 0.03f}}, 40, false, false);
    else
      a.Lathe({{R * 0.965f, H - 0.016f}, {R * 0.80f, H - 0.014f}, {R * 0.78f, H - 0.018f}, {0.001f, H - 0.016f}}, 40, false, false);
    if (!open)
      for (const vec3 &at : {vec3(R * 0.62f, H - 0.017f, 0), vec3(-R * 0.66f, H - 0.017f, 0)}) {
        a.Begin("bungs", S(Mat::Metal, {0.45f, 0.45f, 0.45f}));
        a.Cylinder(at, at.x > 0 ? 0.030f : 0.018f, 0.012f, 20, 0.003f);
      }
  } else {
    const float bulge = b.p.F("bulge");
    const int staves = b.p.I("staves");
    Surface wood = S(Mat::Wood, b.p.C("color"), 1.0f, 2);
    const auto radius = [&](float v) { const float u = v * 2.0f - 1.0f; return R * (1.0f - bulge * u * u); };
    for (int k = 0; k < staves; ++k) { // single staves, each from its own plank
      a.Begin("staves", Vary(wood, b.rng, 0.09f));
      const float a0 = 2.0f * kPi * (float)k / (float)staves, wa = 2.0f * kPi / (float)staves, gap = 0.0011f / R + 0.002f * b.wear * b.rng();
      const float push = b.rng.Signed(0.0015f) * (1.0f + b.wear), half = R * wa * 0.5f;
      a.warp = [=](const vec3 &p) {
        const float v = p.y / H, r = radius(v) + push + p.z;
        const float an = a0 + (p.x / half) * (wa * 0.5f - gap);
        return vec3(std::sin(an) * r, p.y, std::cos(an) * r);
      };
      a.RoundedBox({-half, 0, -0.020f}, {half, H, 0}, 0.0045f, 2, {3, 12, 1});
    }
    a.warp = nullptr;
    const int hoops = b.p.I("hoops");
    for (int i = 0; i < hoops; ++i) {
      const float u = hoops == 1 ? 0.5f : (float)i / (float)(hoops - 1);
      const float v = 0.06f + 0.88f * (u < 0.5f ? u * 0.72f : 1.0f - (1.0f - u) * 0.72f), y = H * v, w = 0.019f, r0 = radius((y - w) / H) + 0.0035f, r1 = radius((y + w) / H) + 0.0035f;
      a.Begin("hoops", Vary(S(Mat::Metal, b.p.C("hoop_color")), b.rng, 0.03f));
      a.Lathe({{r0 - 0.004f, y - w}, {r0 - 0.0005f, y - w}, {r0, y - w + 0.0012f}, {r1, y + w - 0.0012f}, {r1 - 0.0005f, y + w}, {r1 - 0.004f, y + w}}, 48, false, false);
      const float an = b.rng.Range(0, 2 * kPi);
      With m(a, Turn(glm::degrees(an), Y) * Move({0, y, (r0 + r1) * 0.5f - 0.001f}) * Turn(90, X));
      for (const float x : {-0.012f, 0.012f}) {
        With q(a, Move({x, 0, 0}));
        a.Lathe({{0.0055f, 0}, {0.0045f, 0.003f}, {0.0005f, 0.0042f}}, 10, false, false);
      }
    }
    if (open) {
      a.Begin("inside", S(Mat::Wood, b.p.C("color") * 0.5f));
      a.Lathe({{radius(0.05f) - 0.018f, 0.05f}, {0.001f, 0.05f}}, 36, false, false);
    } else {
      const float r = radius(0.97f) - 0.016f, y = H - 0.035f;
      for (const float side : {1.0f, 0.0f}) { // heads made of boards
        const int n = 5;
        for (int i = 0; i < n; ++i) {
          const float x0 = -r + 2.0f * r * (float)i / (float)n + 0.0007f, x1 = -r + 2.0f * r * (float)(i + 1) / (float)n - 0.0007f;
          std::vector<vec2> o;
          for (int k = 0; k <= 6; ++k) {
            const float x = glm::mix(x0, x1, (float)k / 6.0f);
            o.push_back({x, -std::sqrt(std::max(0.0f, r * r - x * x))});
          }
          for (int k = 6; k >= 0; --k) {
            const float x = glm::mix(x0, x1, (float)k / 6.0f);
            o.push_back({x, std::sqrt(std::max(0.0f, r * r - x * x))});
          }
          a.Begin("head", Vary(wood, b.rng, 0.08f));
          With m(a, Move({0, side > 0 ? y : 0.02f, 0}) * Turn(-90, X));
          a.Extrude(o, 0, 0.014f, 0.002f);
        }
      }
    }
  }
  if (!b.p.S("label").empty()) {
    PropDecal d;
    d.type = "label";
    d.part = b.p.S("style") == "drum" ? "body" : "head";
    d.face = b.p.S("style") == "drum" ? "front" : "top";
    d.text = b.p.S("label");
    d.size = R * 0.9f;
    d.v = 0.5f;
    a.AddDecal(d, b.rng.Next());
  }
  const bool drum = b.p.S("style") == "drum";
  static const char *const types[] = {"rust", "drip", "stain"};
  if (drum)
    Mark(b, {{"body", "front"}, {"body", "left"}, {"body", "right"}, {"head", "top"}}, 0.14f, types, 3, b.p.F("stains"));
  else
    Stain(b, {{"staves", "front"}, {"staves", "left"}, {"head", "top"}}, 0.12f, true);
}

void BuildShelf(Build &b) {
  Assembly &a = b.a;
  const float W = b.p.F("width"), H = b.p.F("height"), D = b.p.F("depth"), hw = W * 0.5f, hd = D * 0.5f;
  const bool metal = b.p.S("style") == "metal";
  const Surface frame = metal ? S(Mat::PaintedMetal, b.p.C("color")) : S(Mat::Wood, b.p.C("color"));
  const int levels = b.p.I("levels");
  const float t = metal ? 0.028f : 0.024f, post = metal ? 0.036f : 0.045f, mess = 1.0f - b.p.F("tidiness");
  for (const float x : {-1.0f, 1.0f})
    for (const float z : {-1.0f, 1.0f}) {
      Surface s = Vary(frame, b.rng, metal ? 0.01f : 0.05f);
      s.grain = 2;
      a.Begin("posts", s);
      if (metal) { // angle iron
        a.RoundedBox({x > 0 ? hw - post : -hw, 0, z > 0 ? hd - 0.003f : -hd}, {x > 0 ? hw : -hw + post, H, z > 0 ? hd : -hd + 0.003f}, 0.001f, 1);
        a.RoundedBox({x > 0 ? hw - 0.003f : -hw, 0, z > 0 ? hd - post : -hd}, {x > 0 ? hw : -hw + 0.003f, H, z > 0 ? hd : -hd + post}, 0.001f, 1);
      } else {
        a.BoxAt({x * (hw - post * 0.5f), 0, z * (hd - post * 0.5f)}, {post, H, post}, 0.004f);
      }
    }
  const float first = 0.10f, step = (H - first - 0.04f) / (float)(levels - 1);
  for (int i = 0; i < levels; ++i) {
    const float y = first + step * (float)i, sag = 0.006f * W * W * b.rng.Range(0.3f, 1.2f) * (metal ? 0.4f : 1.0f);
    const auto bend = [=](float x) { const float u = x / hw; return -sag * std::max(0.0f, 1.0f - u * u); };
    a.warp = [=](const vec3 &p) { return p + vec3(0, bend(p.x), 0); };
    if (metal) {
      a.Begin("shelves", Vary(frame, b.rng, 0.01f));
      a.RoundedBox({-hw + 0.004f, y - t, -hd + 0.004f}, {hw - 0.004f, y, hd - 0.004f}, 0.003f, 2, {8, 1, 1});
    } else {
      const int n = std::max(2, (int)std::lround(D / 0.14f));
      for (int k = 0; k < n; ++k) {
        Surface s = Vary(frame, b.rng, 0.08f);
        s.grain = 1;
        a.Begin("shelves", s);
        a.RoundedBox({-hw + 0.002f, y - t, -hd + 0.004f + (D - 0.008f) * (float)k / (float)n + 0.0015f}, {hw - 0.002f, y - b.rng.Range(0, 0.002f), -hd + 0.004f + (D - 0.008f) * (float)(k + 1) / (float)n - 0.0015f}, 0.003f, 2, {8, 1, 1});
      }
      a.warp = nullptr;
      for (const float x : {-1.0f, 1.0f}) {
        a.Begin("cleats", Vary(frame, b.rng, 0.06f));
        a.RoundedBox({x * (hw - 0.012f) - 0.010f, y - t - 0.04f, -hd + 0.01f}, {x * (hw - 0.012f) + 0.010f, y - t, hd - 0.01f}, 0.003f, 1);
      }
    }
    a.warp = nullptr;
    const float clear = i + 1 < levels ? step - t : 0.35f;
    float x = -hw + post + b.rng.Range(0.01f, 0.06f);
    const float end = hw - post;
    while (x < end - 0.06f) {
      if (!b.rng.Chance(0.25f + 0.75f * b.p.F("clutter")) || b.p.F("clutter") <= 0.0f) {
        x += b.rng.Range(0.10f, 0.28f);
        continue;
      }
      const float kind = b.rng();
      if (kind < 0.45f) {
        const vec3 s(std::min(b.rng.Range(0.20f, 0.38f), end - x), std::min(b.rng.Range(0.14f, 0.28f), clear * 0.82f), std::min(b.rng.Range(0.22f, 0.34f), D - 0.05f));
        if (s.x < 0.12f)
          break;
        With m(a, Move({x + s.x * 0.5f, y + bend(x + s.x * 0.5f) + 0.001f, b.rng.Signed(0.02f)}) * Turn(b.rng.Signed(3.0f + 9.0f * mess), Y));
        AddCarton(a, b.rng, "contents", s);
        x += s.x + 0.02f + 0.04f * mess;
      } else if (kind < 0.85f) {
        const float r = b.rng.Range(0.032f, 0.055f), h = std::min(b.rng.Range(0.09f, 0.18f), clear * 0.8f);
        const int rows = D > 0.3f ? 2 : 1;
        for (int k = 0; k < rows; ++k) {
          With m(a, Move({x + r, y + bend(x + r) + 0.0005f, hd - 0.05f - r - (float)k * (2.2f * r + 0.01f) + b.rng.Signed(0.012f)}) * Turn(b.rng.Range(0, 360), Y));
          AddJar(a, b.rng, "contents", h, r);
        }
        x += 2.0f * r + b.rng.Range(0.008f, 0.03f);
      } else if (end - x > 0.24f) {
        With m(a, Move({x + 0.12f, y + bend(x + 0.12f) + 0.0005f, 0}));
        AddBookPile(a, b.rng, b.rng.Int(2, 6), 0.21f, 0.3f + 0.5f * mess, "mixed", BookTitles(), "contents", "contents", clear * 0.8f, 0.9f, 16.0f);
        x += 0.28f;
      } else {
        x += 0.1f;
      }
    }
  }
  static const char *const types[] = {"rust", "drip", "stain"};
  if (metal)
    Mark(b, {{"shelves", "front"}, {"posts", "front"}, {"shelves", "top"}}, 0.10f, types, 3, b.p.F("stains"));
  else
    Stain(b, {{"shelves", "top"}, {"shelves", "front"}, {"posts", "front"}}, 0.12f);
}

// ---- Structures -------------------------------------------------------------

void BuildDoor(Build &b) {
  Assembly &a = b.a;
  const float W = b.p.F("width"), H = b.p.F("height"), t = b.p.F("thickness"), hw = W * 0.5f;
  const Mat mat = MatOf(b.p.S("material"));
  const Surface leaf = S(mat, b.p.C("color")), casing = S(mat == Mat::PaintedMetal ? mat : mat == Mat::Wood ? Mat::Wood : Mat::PaintedWood, b.p.C("frame_color"));
  const Surface steel = S(Mat::Metal, {0.60f, 0.59f, 0.56f}, 0.8f);
  if (b.p.B("frame")) {
    const float w = 0.075f, d = 0.08f;
    const auto board = [&](vec3 lo, vec3 hi, int grain, float bevel) {
      Surface s = Vary(casing, b.rng, mat == Mat::Wood ? 0.05f : 0.01f);
      s.grain = grain;
      a.Begin("casing", s);
      a.RoundedBox(lo, hi, bevel, 2);
    };
    for (const float x : {-1.0f, 1.0f}) {
      board({x > 0 ? hw + 0.004f : -hw - w, 0, -d}, {x > 0 ? hw + w : -hw - 0.004f, H + 0.005f, d}, 2, 0.004f);
      for (const float z : {-1.0f, 1.0f}) // architrave
        board({x > 0 ? hw + 0.016f : -hw - w - 0.012f, 0, z > 0 ? d - 0.001f : -d - 0.012f}, {x > 0 ? hw + w + 0.012f : -hw - 0.016f, H + 0.02f, z > 0 ? d + 0.012f : -d + 0.001f}, 2, 0.005f);
      board({x > 0 ? hw - 0.010f : -hw - 0.006f, 0, -t * 0.5f - 0.016f}, {x > 0 ? hw + 0.006f : -hw + 0.010f, H, -t * 0.5f - 0.002f}, 2, 0.002f); // stop
    }
    board({-hw - w, H + 0.005f, -d}, {hw + w, H + w + 0.005f, d}, 1, 0.004f);
    for (const float z : {-1.0f, 1.0f})
      board({-hw - w - 0.012f, H + 0.018f, z > 0 ? d - 0.001f : -d - 0.014f}, {hw + w + 0.012f, H + w + 0.016f, z > 0 ? d + 0.014f : -d + 0.001f}, 1, 0.006f);
  }
  With m(a, Move({-hw + 0.003f, 0.006f, t * 0.5f}) * Turn(-b.p.F("open"), Y));
  const float w = W - 0.006f, h = H - 0.009f;
  AddLeaf(b, "leaf", b.p.S("style"), w, h, t, leaf);
  for (const float y : {0.10f, 0.50f, 0.90f}) {
    a.Begin("hinges", steel);
    a.Cylinder({-0.002f, h * y - 0.045f, 0.004f}, 0.0065f, 0.09f, 12, 0.002f);
    a.RoundedBox({0, h * y - 0.045f, -0.001f}, {0.032f, h * y + 0.045f, 0.0018f}, 0.0005f, 1);
  }
  for (const float side : {0.0f, 180.0f}) {
    With k(a, Move({w - 0.06f, h * 0.465f, side > 0 ? -t : 0.0f}) * Turn(side, Y));
    const float in = side > 0 ? 1.0f : -1.0f; // towards the hinges
    a.Begin("handle", steel);
    a.RoundedBox({-0.021f, -0.11f, -0.0005f}, {0.021f, 0.07f, 0.004f}, 0.003f, 2);
    if (b.p.S("handle") == "knob") {
      AddKnob(a, "handle", steel, 0.027f);
    } else {
      With r(a, Turn(90, X));
      a.Cylinder({0, 0, 0}, 0.010f, 0.045f, 16, 0.002f);
      a.xform = r.keep;
      const float droop = b.wear * b.rng.Range(0, 0.035f);
      a.Tube({{0, 0, 0.044f}, {in * 0.02f, 0, 0.048f}, {in * 0.07f, -droop * 0.6f, 0.048f}, {in * 0.115f, -droop, 0.042f}}, 0.0085f, 12, true, 0.0070f);
      a.xform = r.keep * Turn(90, X);
    }
    a.Begin("keyhole", S(Mat::Rubber, vec3(0.03f)));
    a.RoundedBox({-0.0025f, -0.085f, 0.0035f}, {0.0025f, -0.068f, 0.0046f}, 0.0008f, 1);
  }
  if (!b.p.S("sign").empty()) {
    const std::string text = b.p.S("sign");
    const float sw = std::clamp(0.030f * (float)text.size(), 0.16f, W * 0.62f), sh = 0.085f;
    With k(a, Move({w * 0.5f, h * 0.80f, 0.0f}) * Turn(b.wear > 0.5f ? b.rng.Signed(5) : 0.0f, Z));
    a.Begin("sign", S(Mat::Plastic, {0.88f, 0.87f, 0.82f}));
    const int c = a.ChartCount();
    a.RoundedBox({-sw * 0.5f, -sh * 0.5f, -0.001f}, {sw * 0.5f, sh * 0.5f, 0.006f}, 0.002f, 2);
    PropDecal d;
    d.type = "text";
    d.text = text;
    d.color = "#1C2B3E";
    a.AddDecalAt(c, d, b.rng.Next(), {sw * 0.84f, sh * 0.66f});
  }
  Stain(b, {{"leaf", "front"}, {"leaf", "back"}, {"casing", "front"}}, 0.18f, true);
}

void BuildBench(Build &b) {
  Assembly &a = b.a;
  const float W = b.p.F("width"), D = b.p.F("depth"), H = b.p.F("height"), hw = W * 0.5f, hd = D * 0.5f, t = 0.038f;
  const Surface wood = S(Mat::Wood, b.p.C("color"), 1.0f, 1);
  const vec3 lc = b.p.C("leg_color");
  const std::string legs = b.p.S("legs");
  const bool back = b.p.B("back");
  for (const float x : {-1.0f, 1.0f}) {
    With m(a, Move({x * (hw - 0.19f), 0, 0}));
    if (legs == "stone") {
      a.Begin("legs", S(Mat::Concrete, lc));
      a.Loft({{0, 0.075f, hd * 0.92f, 0, 0, 9}, {0.02f, 0.078f, hd * 0.94f, 0, 0, 9}, {0.05f, 0.075f, hd * 0.92f, 0, 0, 9}, {H * 0.5f, 0.055f, hd * 0.74f, 0, 0, 9}, {H - t - 0.05f, 0.068f, hd * 0.88f, 0, 0, 9}, {H - t, 0.070f, hd * 0.90f, 0, 0, 9}}, 32, true, true);
      if (back) {
        a.Begin("back_posts", S(Mat::Metal, {0.30f, 0.31f, 0.31f}));
        With p(a, Move({0, H - t, -hd + 0.03f}) * Turn(-10, X));
        a.BoxAt({0, 0, 0}, {0.045f, 0.50f, 0.010f}, 0.003f);
      }
    } else if (legs == "iron") {
      const Surface iron = S(Mat::PaintedMetal, lc * 0.5f);
      AddPipe(a, "legs", iron, {{0, 0.012f, hd - 0.02f}, {0, H - t - 0.012f, hd - 0.05f}, {0, H - t - 0.012f, -hd + 0.03f}, {0, back ? H + 0.44f : H - t, -hd - (back ? 0.05f : -0.03f)}}, 0.013f, 0.06f, 12);
      AddPipe(a, "legs", iron, {{0, 0.012f, -hd + 0.02f}, {0, H - t - 0.012f, -hd + 0.07f}}, 0.013f, 0, 12);
      for (const float z : {hd - 0.02f, -hd + 0.02f})
        a.Cylinder({0, 0, z}, 0.026f, 0.012f, 14, 0.003f);
    } else {
      for (const float z : {-1.0f, 1.0f}) {
        With p(a, Move({0, 0, z * (hd - 0.045f)}));
        AddLeg(a, "legs", Leg::Square, z < 0 && back ? H + 0.46f : H - t, 0.062f, Vary(wood, b.rng, 0.05f));
      }
      a.Begin("legs", Vary(wood, b.rng, 0.05f));
      a.RoundedBox({-0.016f, H - t - 0.07f, -hd + 0.05f}, {0.016f, H - t, hd - 0.05f}, 0.003f, 2);
    }
  }
  const int n = b.p.I("slats");
  for (int i = 0; i < n; ++i) {
    const float z0 = -hd + D * (float)i / (float)n, z1 = -hd + D * (float)(i + 1) / (float)n, g = n > 1 ? 0.006f : 0.0f;
    a.Begin("seat", Vary(wood, b.rng, 0.08f));
    const float sag = b.rng.Range(0.0f, 0.004f) * (1.0f + b.wear);
    a.warp = [=](const vec3 &p) { const float u = p.x / hw; return p - vec3(0, sag * (1.0f - u * u), 0); };
    a.RoundedBox({-hw + b.rng.Range(0, 0.006f), H - t, z0 + g}, {hw - b.rng.Range(0, 0.006f), H, z1 - g}, 0.006f, 3, {8, 1, 1});
    a.warp = nullptr;
  }
  if (back) {
    With m(a, Move({0, H, -hd + (legs == "iron" ? 0.0f : 0.045f)}) * Turn(legs == "wood" ? 0.0f : -9.0f, X));
    for (const float y : {0.16f, 0.32f}) {
      a.Begin("backrest", Vary(wood, b.rng, 0.08f));
      a.RoundedBox({-hw + b.rng.Range(0, 0.006f), y, 0}, {hw - b.rng.Range(0, 0.006f), y + 0.115f, 0.026f}, 0.006f, 3);
    }
  }
  Stain(b, {{"seat", "top"}, {"backrest", "front"}, {"legs", "front"}}, 0.13f);
}

void BuildLampPost(Build &b) {
  Assembly &a = b.a;
  const float H = b.p.F("height"), arm = b.p.F("arm");
  const Surface iron = S(Mat::PaintedMetal, b.p.C("color"));
  const std::string style = b.p.S("style");
  With tilt(a, Turn(b.p.F("lean"), glm::normalize(vec3(b.rng.Signed(1), 0, b.rng.Signed(1) + 0.01f))));
  a.Begin("base", iron);
  a.Loft({{-0.02f, 0.20f, 0.20f, 0, 0, 2}, {0.02f, 0.20f, 0.20f, 0, 0, 2}, {0.05f, 0.19f, 0.19f, 0, 0, 2}, {0.06f, 0.155f, 0.155f, 0, 0, 2, true}, {0.10f, 0.145f, 0.145f, 0, 0, 2}, {0.34f, 0.118f, 0.118f, 0, 0, 2}, {0.44f, 0.095f, 0.095f, 0, 0, 2},
          {0.46f, 0.115f, 0.115f, 0, 0, 2}, {0.49f, 0.118f, 0.118f, 0, 0, 2}, {0.52f, 0.108f, 0.108f, 0, 0, 2}, {0.55f, 0.075f, 0.075f, 0, 0, 2}}, 32, false, true);
  a.Begin("pole", iron);
  const float y1 = H;
  a.Lathe({{0.068f, 0.54f}, {0.062f, 1.1f}, {0.060f, H * 0.45f}, {0.072f, H * 0.45f + 0.02f}, {0.074f, H * 0.45f + 0.05f}, {0.058f, H * 0.45f + 0.075f}, {0.050f, H * 0.8f}, {0.044f, y1 - 0.06f}, {0.058f, y1 - 0.04f}, {0.060f, y1 - 0.01f}, {0.045f, y1 + 0.005f}}, 24, false, true);
  const auto lantern = [&](bool up) {
    // Origin: hanging point (or seat when `up`). Four-sided glass body.
    const float lo = up ? 0.05f : -0.42f;
    a.Begin("lantern", iron);
    const auto sq = [](float y, float r) { return Ring{y, r, r, 0, 0, 14.0f}; };
    a.Loft({sq(lo - 0.02f, 0.06f), sq(lo, 0.088f), sq(lo + 0.014f, 0.088f)}, 32, true, true);
    a.Loft({sq(lo + 0.30f, 0.152f), sq(lo + 0.315f, 0.156f), sq(lo + 0.325f, 0.145f), sq(lo + 0.375f, 0.065f), sq(lo + 0.385f, 0.040f), sq(lo + 0.40f, 0.040f), sq(lo + 0.41f, 0.012f)}, 32, true, true);
    for (const float x : {-1.0f, 1.0f})
      for (const float z : {-1.0f, 1.0f})
        a.Tube({{x * 0.080f, lo + 0.01f, z * 0.080f}, {x * 0.138f, lo + 0.305f, z * 0.138f}}, 0.008f, 8, false);
    if (!up)
      a.Cylinder({0, lo + 0.40f, 0}, 0.010f, std::max(0.01f, -lo - 0.40f), 10);
    Surface glass = b.p.B("lit") ? S(Mat::Glow, b.p.C("light_color")) : S(Mat::Glass, glm::mix(b.p.C("light_color"), vec3(0.45f), 0.6f));
    a.Begin("glass", glass);
    a.Loft({sq(lo + 0.012f, 0.076f), sq(lo + 0.302f, 0.134f)}, 32, false, false);
  };
  if (style == "top") {
    With m(a, Move({0, H, 0}));
    lantern(true);
  } else {
    for (const float side : style == "double" ? std::vector<float>{1.0f, -1.0f} : std::vector<float>{1.0f}) {
      With m(a, Move({0, H - 0.10f, 0}) * Turn(side > 0 ? 0.0f : 180.0f, Y));
      std::vector<vec3> path;
      for (int i = 0; i <= 16; ++i) { // swan neck
        const float t = (float)i / 16.0f;
        path.push_back({arm * (t < 0.999f ? t : 1.0f), 0.30f * std::sin(t * kPi * 0.94f) * arm / 0.6f, 0});
      }
      a.Begin("arm", iron);
      a.Tube(path, 0.024f, 14, true, 0.017f);
      AddPipe(a, "arm", iron, {{0.02f, -0.16f, 0}, {arm * 0.22f, -0.02f, 0}, {arm * 0.34f, 0.24f * arm / 0.6f, 0}}, 0.011f, 0.10f, 10);
      With l(a, Move(path.back()));
      lantern(false);
    }
    With f(a, Move({0, H, 0}));
    a.Begin("finial", iron);
    a.Lathe({{0.045f, 0}, {0.030f, 0.02f}, {0.040f, 0.05f}, {0.046f, 0.075f}, {0.035f, 0.10f}, {0.012f, 0.12f}, {0.0008f, 0.17f}}, 20, false, false);
  }
  static const char *const types[] = {"rust", "drip"};
  Mark(b, {{"base", "front"}, {"pole", "front"}, {"pole", "left"}}, 0.10f, types, 2, b.p.F("stains"));
}

void BuildPillar(Build &b) {
  Assembly &a = b.a;
  const float H = b.p.F("height"), R = b.p.F("radius"), q = R / 0.23f;
  const bool square = b.p.S("style") == "square", flutes = b.p.B("flutes");
  Surface stone = S(MatOf(b.p.S("material")), b.p.C("color"));
  stone.moss = b.p.F("moss");
  a.Begin("base", stone);
  a.BoxAt({0, 0, 0}, {0.68f * q, 0.13f * q, 0.68f * q}, 0.012f, 3);
  const float pw = square ? 12.0f : 2.0f, y0 = 0.13f * q;
  const int seg = 48;
  const auto ring = [&](float r, float y) { return Ring{y, R * r, R * r, 0, 0, pw}; };
  a.Loft({ring(1.38f, y0), ring(1.42f, y0 + 0.02f * q), ring(1.42f, y0 + 0.05f * q), ring(1.34f, y0 + 0.07f * q), ring(1.20f, y0 + 0.078f * q), ring(1.18f, y0 + 0.095f * q), ring(1.24f, y0 + 0.105f * q), ring(1.26f, y0 + 0.125f * q), ring(1.18f, y0 + 0.145f * q), ring(1.06f, y0 + 0.155f * q)}, seg, false, true);
  const float s0 = y0 + 0.15f * q, top = H - 0.30f * q;
  a.Begin("shaft", stone);
  std::vector<Ring> shaft;
  for (int i = 0; i <= 10; ++i) {
    const float t = (float)i / 10.0f; // entasis
    shaft.push_back(ring(1.04f - 0.10f * t * t, glm::mix(s0, top, t)));
  }
  if (flutes) {
    const int n = square ? 0 : 18;
    if (!square)
      a.warp = [=](const vec3 &p) {
        const float an = std::atan2(p.x, p.z), c = std::abs(std::sin(an * (float)n * 0.5f));
        const float end = Smooth(s0, s0 + 0.10f, p.y) * Smooth(top, top - 0.10f, p.y);
        const float k = 1.0f - 0.085f * end * std::pow(c, 0.8f);
        return vec3(p.x * k, p.y, p.z * k);
      };
    a.Loft(shaft, square ? seg : 108, false, false);
    a.warp = nullptr;
    if (square)
      for (int side = 0; side < 4; ++side) { // raised panels
        With m(a, Turn(90.0f * (float)side, Y));
        a.RoundedBox({-R * 0.62f, s0 + 0.12f, R * 0.86f}, {R * 0.62f, top - 0.12f, R * 1.03f}, 0.010f, 2);
      }
  } else {
    a.Loft(shaft, seg, false, false);
  }
  a.Begin("capital", stone);
  a.Loft({ring(0.94f, top - 0.002f), ring(1.02f, top + 0.006f * q), ring(1.05f, top + 0.02f * q), ring(1.0f, top + 0.034f * q), ring(0.96f, top + 0.045f * q), ring(0.98f, top + 0.08f * q), ring(1.16f, top + 0.125f * q), ring(1.34f, top + 0.15f * q), ring(1.38f, top + 0.17f * q)}, seg, true, true);
  a.BoxAt({0, top + 0.165f * q, 0}, {0.68f * q, H - top - 0.165f * q, 0.68f * q}, 0.012f, 3);
  Stain(b, {{"shaft", "front"}, {"shaft", "left"}, {"shaft", "right"}, {"base", "front"}}, 0.22f, true);
  Crack(b, {{"shaft", "front"}, {"shaft", "right"}, {"capital", "front"}}, 0.35f);
}

void BuildStairs(Build &b) {
  Assembly &a = b.a;
  const int n = b.p.I("steps");
  const float W = b.p.F("width"), H = b.p.F("rise"), L = b.p.F("run"), sh = H / (float)n, sd = L / (float)n, tt = std::min(0.035f, sh * 0.2f);
  const Mat mat = MatOf(b.p.S("material"));
  {
    With m(a, Turn(-90, Y)); // outline x -> world z
    std::vector<vec2> o = {{L * 0.5f, 0}, {L * 0.5f, H - tt}};
    for (int i = n - 1; i >= 0; --i) {
      const float z = -L * 0.5f + sd * (float)i;
      o.push_back({z, sh * (float)(i + 1) - tt});
      o.push_back({z, sh * (float)i - (i ? tt : 0.0f)});
    }
    a.Begin("body", S(mat, b.p.C("color")));
    a.Extrude(o, -W * 0.5f, W * 0.5f, 0.003f);
  }
  for (int i = 0; i < n; ++i) {
    Surface s = Vary(S(mat == Mat::PaintedWood ? Mat::Wood : mat, b.p.C("tread_color"), 1.0f, 1), b.rng, 0.03f);
    a.Begin("treads", s);
    const float z = -L * 0.5f + sd * (float)i, y = sh * (float)(i + 1);
    const float hollow = 0.006f * b.wear;
    a.warp = [=](const vec3 &p) { const float u = p.x / (W * 0.32f), v = Saturate((z + sd * 0.6f - p.z) / (sd * 0.6f)); return p - vec3(0, hollow * std::exp(-u * u) * v, 0); };
    a.RoundedBox({-W * 0.5f - 0.012f, y - tt, z - 0.022f}, {W * 0.5f + 0.012f, y, std::min(z + sd + 0.004f, L * 0.5f)}, std::min(0.009f, tt * 0.4f), 3, {8, 1, 2});
    a.warp = nullptr;
  }
  const std::string rail = b.p.S("rail");
  if (rail != "none") {
    const bool wood = rail == "wood";
    const Surface iron = S(Mat::PaintedMetal, {0.17f, 0.19f, 0.20f}), hand = wood ? S(Mat::Wood, {0.42f, 0.25f, 0.14f}, 0.8f, 2) : iron;
    for (const float side : {-1.0f, 1.0f}) {
      const float x = side * (W * 0.5f - 0.05f);
      const vec3 from(x, sh + 0.90f, -L * 0.5f + sd * 0.5f), to(x, H + 0.90f, L * 0.5f - sd * 0.5f);
      for (int i = 0; i < n; ++i) {
        const bool main = i == 0 || i == n - 1;
        const float z = -L * 0.5f + sd * ((float)i + 0.5f), y = sh * (float)(i + 1);
        a.Begin("balusters", iron);
        a.Cylinder({x, y - 0.002f, z}, main ? 0.019f : 0.0095f, 0.902f, main ? 16 : 10);
        if (main)
          a.Cylinder({x, y - 0.002f, z}, 0.034f, 0.014f, 16, 0.004f);
      }
      AddPipe(a, "handrail", hand, {from + vec3(0, 0.0f, -0.22f), from, to, to + vec3(0, 0, 0.18f)}, wood ? 0.030f : 0.022f, 0.10f, 16);
    }
  }
  Stain(b, {{"body", "left"}, {"body", "right"}, {"treads", "top"}}, 0.25f);
  Crack(b, {{"body", "left"}, {"body", "right"}, {"treads", "top"}}, 0.35f);
}

void BuildFence(Build &b) {
  Assembly &a = b.a;
  const float W = b.p.F("width"), H = b.p.F("height"), hw = W * 0.5f;
  const std::string style = b.p.S("style"), tips = b.p.S("tips");
  const int boards = b.p.I("boards");
  const int posts = std::max(2, (int)std::lround(W / 1.3f) + 1);
  if (style == "iron") {
    const Surface iron = S(Mat::PaintedMetal, b.p.C("color") * 0.45f);
    for (const float y : {0.14f, H - 0.18f}) {
      a.Begin("rails", iron);
      a.RoundedBox({-hw, y, -0.016f}, {hw, y + 0.016f, 0.016f}, 0.003f, 2);
    }
    for (int i = 0; i < boards; ++i) {
      if (b.rng.Chance(b.p.F("broken")))
        continue;
      const float x = -hw + W * ((float)i + 0.5f) / (float)boards;
      With m(a, Move({x, 0.05f, 0}) * Turn(b.rng.Signed(1.5f * b.wear), Z));
      a.Begin("bars", iron);
      const float r = 0.008f, top = H - 0.14f;
      std::vector<vec2> p = {{r, 0}, {r, top}};
      if (tips == "pointed")
        for (const vec2 &q : {vec2(r * 2.0f, top + 0.004f), vec2(r * 2.0f, top + 0.012f), vec2(r, top + 0.016f), vec2(r * 2.3f, top + 0.045f), vec2(0.0005f, top + 0.12f)})
          p.push_back(q);
      else if (tips == "rounded")
        for (const vec2 &q : {vec2(r * 1.9f, top + 0.012f), vec2(r * 2.2f, top + 0.026f), vec2(r * 1.5f, top + 0.042f), vec2(0.0005f, top + 0.048f)})
          p.push_back(q);
      a.Lathe(p, 12);
    }
    for (int i = 0; i < posts; ++i) {
      const float x = -hw + 0.03f + (W - 0.06f) * (float)i / (float)(posts - 1);
      a.Begin("posts", iron);
      a.BoxAt({x, 0, 0}, {0.055f, H, 0.055f}, 0.005f);
      With m(a, Move({x, H, 0}));
      a.Lathe({{0.036f, 0}, {0.036f, 0.01f}, {0.014f, 0.02f}, {0.030f, 0.045f}, {0.024f, 0.072f}, {0.0005f, 0.082f}}, 16, true, false);
    }
    static const char *const types[] = {"rust"};
    Mark(b, {{"posts", "front"}}, 0.06f, types, 1, b.p.F("stains"));
    return;
  }
  const Surface wood = S(MatOf(b.p.S("material")), b.p.C("color"));
  for (int i = 0; i < posts; ++i) {
    const float x = -hw + 0.05f + (W - 0.10f) * (float)i / (float)(posts - 1);
    With m(a, Move({x, 0, 0}) * Turn(b.rng.Signed(0.8f + 2.0f * b.wear), Z) * Turn(b.rng.Signed(1.0f + 2.0f * b.wear), X));
    Surface s = Vary(wood, b.rng, 0.07f);
    s.grain = 2;
    a.Begin("posts", s);
    a.BoxAt({0, -0.01f, 0}, {0.10f, H * 1.02f, 0.10f}, 0.008f, 2);
    a.BoxAt({0, H * 1.01f, 0}, {0.122f, 0.022f, 0.122f}, 0.007f, 2);
  }
  for (const float y : {0.24f, 0.76f}) {
    With m(a, Move({0, H * y, 0}) * Turn(b.rng.Signed(0.5f), Z));
    a.Begin("rails", Vary(wood, b.rng, 0.07f));
    a.RoundedBox({-hw, 0, 0.030f}, {hw, 0.085f, 0.062f}, 0.005f, 2);
  }
  const float pitch = W / (float)boards, bw = style == "boards" ? pitch * 0.96f : std::min(0.095f, pitch * 0.55f);
  for (int i = 0; i < boards; ++i) {
    if (b.rng.Chance(b.p.F("broken")))
      continue;
    const float x = -hw + pitch * ((float)i + 0.5f), h = H * b.rng.Range(0.96f, 1.0f);
    const bool snapped = b.rng.Chance(b.p.F("broken") * 0.5f);
    const float top = snapped ? h * b.rng.Range(0.45f, 0.8f) : h;
    std::vector<vec2> o = {{-bw * 0.5f, 0}, {bw * 0.5f, 0}};
    if (snapped) {
      for (int k = 0; k <= 5; ++k)
        o.push_back({bw * (0.5f - (float)k / 5.0f), top + b.rng.Signed(0.05f)});
    } else if (tips == "pointed") {
      o.insert(o.end(), {{bw * 0.5f, top - bw * 0.55f}, {0, top}, {-bw * 0.5f, top - bw * 0.55f}});
    } else if (tips == "rounded") {
      for (int k = 0; k <= 8; ++k)
        o.push_back({bw * 0.5f * std::cos(kPi * (float)k / 8.0f), top - bw * 0.5f + bw * 0.5f * std::sin(kPi * (float)k / 8.0f)});
    } else {
      o.insert(o.end(), {{bw * 0.5f, top}, {-bw * 0.5f, top}});
    }
    With m(a, Move({x, 0.045f + b.rng.Range(0, 0.012f), 0.062f}) * Turn(b.rng.Signed(0.6f + 2.5f * b.wear), Z));
    Surface s = Vary(wood, b.rng, 0.11f);
    s.grain = 2;
    a.Begin("boards", s);
    a.Extrude(o, 0, 0.019f, 0.003f);
    if (!snapped)
      for (const float y : {0.24f, 0.76f})
        for (const float nx : {-0.25f, 0.25f})
          AddNail(a, {bw * nx, H * y - 0.01f, 0.019f}, Z);
  }
  Stain(b, {{"boards", "front"}, {"posts", "front"}}, 0.10f);
}

void BuildTombstone(Build &b) {
  Assembly &a = b.a;
  const float W = b.p.F("width"), H = b.p.F("height"), T = b.p.F("thickness"), hw = W * 0.5f;
  Surface stone = S(Mat::Stone, b.p.C("color"));
  stone.moss = b.p.F("moss");
  const std::string style = b.p.S("style");
  a.Begin("base", Vary(stone, b.rng, 0.03f));
  a.BoxAt({0, 0, 0}, {W + 0.18f, 0.10f, T + 0.20f}, 0.014f, 3);
  const float lean = b.p.F("lean");
  With m(a, Move({0, 0.085f, 0}) * Turn(b.rng.Signed(lean), Z) * Turn(b.rng.Signed(lean), X));
  stone.engraved = true;
  a.Begin("stone", stone);
  const float h = H;
  std::vector<vec2> o;
  if (style == "cross") {
    const float w = W * 0.19f, y = h * 0.66f;
    o = {{-w * 1.25f, 0}, {w * 1.25f, 0}, {w, y - w}, {hw, y - w * 1.1f}, {hw, y + w * 1.1f}, {w, y + w}, {w * 1.1f, h}, {-w * 1.1f, h}, {-w, y + w}, {-hw, y + w * 1.1f}, {-hw, y - w * 1.1f}, {-w, y - w}};
  } else if (style == "pointed") {
    o = {{-hw, 0}, {hw, 0}, {hw, h * 0.76f}};
    for (int i = 1; i < 8; ++i) {
      const float t = (float)i / 8.0f;
      o.push_back({hw * (1.0f - t * t), h * (0.76f + 0.24f * (1.0f - (1.0f - t) * (1.0f - t)))});
    }
    o.push_back({0, h});
    for (int i = 7; i > 0; --i) {
      const float t = (float)i / 8.0f;
      o.push_back({-hw * (1.0f - t * t), h * (0.76f + 0.24f * (1.0f - (1.0f - t) * (1.0f - t)))});
    }
    o.push_back({-hw, h * 0.76f});
  } else if (style == "flat") {
    o = {{-hw, 0}, {hw, 0}, {hw, h * 0.95f}, {hw * 0.92f, h}, {-hw * 0.92f, h}, {-hw, h * 0.95f}};
  } else {
    const float r = std::min(hw * 0.84f, h * 0.45f), y = h - r;
    o = {{-hw, 0}, {hw, 0}, {hw, y}, {r, y}};
    for (int i = 1; i < 16; ++i)
      o.push_back({r * std::cos(kPi * (float)i / 16.0f), y + r * std::sin(kPi * (float)i / 16.0f)});
    o.insert(o.end(), {{-r, y}, {-hw, y}});
  }
  a.Extrude(o, -T * 0.5f, T * 0.5f, 0.012f);
  const int face = a.FindChart("stone", "front");
  const float v = style == "cross" ? 0.34f : 0.40f;
  PropDecal d;
  d.type = "text";
  d.text = WrapText(b.p.S("name"), 14);
  d.v = v;
  if (!d.text.empty())
    a.AddDecalAt(face, d, b.rng.Next(), {W * 0.72f, style == "cross" ? W * 0.16f : h * 0.17f});
  d.text = b.p.S("dates");
  d.v = v + (style == "cross" ? 0.16f : 0.17f);
  if (!d.text.empty())
    a.AddDecalAt(face, d, b.rng.Next(), {W * (style == "cross" ? 0.3f : 0.56f), h * 0.06f});
  Stain(b, {{"stone", "front"}, {"stone", "back"}, {"base", "front"}}, 0.16f, true);
  Crack(b, {{"stone", "front"}, {"stone", "front"}, {"stone", "back"}}, 0.35f);
}

void BuildArchway(Build &b) {
  Assembly &a = b.a;
  const float O = b.p.F("width") * 0.5f, H = b.p.F("height"), D = b.p.F("depth") * 0.5f, P = b.p.F("pier"), irr = b.p.F("irregular");
  Surface stone = S(Mat::Stone, b.p.C("color"));
  stone.moss = b.p.F("moss");
  const std::string style = b.p.S("style");
  const auto block = [&](const char *part, vec3 lo, vec3 hi) {
    const float j = 0.012f * irr;
    a.Begin(part, Vary(stone, b.rng, 0.05f + 0.07f * irr));
    a.RoundedBox(lo + vec3(b.rng.Signed(j), 0.002f, b.rng.Signed(j)), hi + vec3(b.rng.Signed(j), -0.002f, b.rng.Signed(j)), 0.012f + 0.010f * irr, 3);
  };
  const float rise = style == "flat" ? 0.0f : style == "pointed" ? O * 1.25f : O, spring = std::max(0.5f, H - rise);
  const int rows = std::max(2, (int)std::lround((spring - 0.16f) / 0.34f));
  for (const float s : {-1.0f, 1.0f}) {
    const float in = s * O, out = s * (O + P), x0 = std::min(in, out), x1 = std::max(in, out);
    block("base", {x0 - 0.05f, 0, -D - 0.05f}, {x1 + 0.05f, 0.16f, D + 0.05f});
    for (int i = 0; i < rows; ++i) {
      const float y0 = 0.16f + (spring - 0.16f) * (float)i / (float)rows, y1 = 0.16f + (spring - 0.16f) * (float)(i + 1) / (float)rows;
      if (i % 2) {
        const float c = glm::mix(x0, x1, b.rng.Range(0.42f, 0.58f));
        block("piers", {x0, y0, -D}, {c - 0.002f, y1, D});
        block("piers", {c + 0.002f, y0, -D}, {x1, y1, D});
      } else {
        block("piers", {x0, y0, -D}, {x1, y1, D});
      }
    }
  }
  if (style == "flat") {
    block("lintel", {-O - P - 0.06f, H, -D - 0.04f}, {O + P + 0.06f, H + 0.40f, D + 0.04f});
    return;
  }
  // Wedge stones between an inner and an outer curve.
  const float th = P * 0.82f;
  const auto curve = [&](float t, float off) { // t 0..1 from right to left
    if (style == "round")
      return vec2(std::cos(kPi * t), std::sin(kPi * t)) * (O + off) + vec2(0, spring);
    const float side = t < 0.5f ? 1.0f : -1.0f, u = t < 0.5f ? t * 2.0f : (1.0f - t) * 2.0f;
    // Two circles centred beyond the opposite springing point.
    const float R = (rise * rise + O * O) / (2.0f * O), cx = O - R, end = std::atan2(rise, -cx), an = end * u;
    vec2 p(cx + (R + off) * std::cos(an), (R + off) * std::sin(an));
    p.x = std::max(0.0f, p.x);
    return vec2(p.x * side, p.y + spring);
  };
  const int n = 2 * std::max(4, (int)std::lround(O * 5.0f)) + 1;
  for (int i = 0; i < n; ++i) {
    const float t0 = (float)i / (float)n, t1 = (float)(i + 1) / (float)n;
    const bool key = i == n / 2;
    const float extra = key ? 0.07f : 0.0f, g = 0.0012f;
    std::vector<vec2> o;
    for (int k = 0; k <= 4; ++k)
      o.push_back(curve(glm::mix(t0 + g, t1 - g, (float)k / 4.0f), key ? -0.03f : 0.0f));
    for (int k = 4; k >= 0; --k)
      o.push_back(curve(glm::mix(t0 + g, t1 - g, (float)k / 4.0f), th + extra + b.rng.Range(0, 0.012f * irr)));
    a.Begin(key ? "keystone" : "arch", Vary(stone, b.rng, 0.05f + 0.07f * irr));
    const float j = b.rng.Signed(0.014f * irr);
    a.Extrude(o, -D - (key ? 0.04f : 0.0f) + j, D + (key ? 0.04f : 0.0f) + j, 0.011f);
  }
  Stain(b, {{"piers", "front"}, {"arch", "front"}, {"base", "front"}}, 0.25f, true);
  Crack(b, {{"piers", "front"}, {"arch", "front"}}, 0.3f);
}

void BuildTree(Build &b) {
  Assembly &a = b.a;
  const float H = b.p.F("height"), R = b.p.F("trunk"), C = b.p.F("crown"), crooked = b.p.F("crooked");
  const std::string style = b.p.S("style");
  Surface bark = S(Mat::Bark, b.p.C("bark_color"), 1.0f, 0, 0.8f);
  bark.moss = b.p.F("moss");
  Surface leaves = S(Mat::Foliage, b.p.C("color"), 1.0f, 0, 0.62f);
  a.Begin("trunk", bark);
  const float total = style == "pine" ? H + C * 1.1f : H * 1.25f;
  const float w1 = b.rng.Range(0, 6.28f), w2 = b.rng.Range(0, 6.28f), amp = style == "pine" ? 0.03f : 0.16f * crooked;
  const auto spine = [&](float t) { // 0..1 along the trunk
    return vec3(amp * H * 0.45f * (std::sin(t * 3.4f + w1) - std::sin(w1)), total * t, amp * H * 0.45f * (std::sin(t * 2.9f + w2) - std::sin(w2)));
  };
  const auto thickness = [&](float t) { return R * std::max(0.10f, std::pow(1.0f - t, 0.75f)) * (1.0f + 0.85f * std::exp(-t * total / 0.16f)); };
  // Roots: the foot swells in a few lobes.
  const uint32_t lobes = (uint32_t)b.rng.Int(4, 6);
  const float phase = b.rng.Range(0, 6.28f);
  std::vector<Ring> rings;
  for (int i = 0; i <= 18; ++i) {
    const float t = std::pow((float)i / 18.0f, 1.5f);
    const vec3 p = spine(t);
    const float r = thickness(t);
    rings.push_back({p.y - 0.05f * (1.0f - t), r, r, p.x, p.z, 2});
  }
  a.warp = [=](const vec3 &p) {
    const float k = 0.34f * std::exp(-std::max(0.0f, p.y) / 0.22f), an = std::atan2(p.z, p.x);
    const float f = 1.0f + k * std::cos(an * (float)lobes + phase) + 0.05f * std::sin(an * 3.0f + p.y * 2.2f);
    return vec3(p.x * f, p.y, p.z * f);
  };
  a.Loft(rings, 24, false, true);
  a.warp = nullptr;
  if (style == "pine") {
    const int layers = 7;
    for (int i = 0; i < layers; ++i) {
      const float t = (float)i / (float)(layers - 1), y = glm::mix(H * 0.28f, total * 0.93f, t), r = C * glm::mix(0.95f, 0.20f, t), h = glm::mix(0.95f, 0.55f, t) * C * 0.72f;
      const vec3 c = spine(y / total);
      const uint32_t s = b.rng.Next();
      a.Begin("foliage", Vary(leaves, b.rng, 0.06f));
      a.warp = [=](const vec3 &p) {
        const vec2 q(p.x - c.x, p.z - c.z);
        const float an = std::atan2(q.y, q.x), rr = glm::length(q) / r;
        const float jag = 1.0f + 0.30f * rr * (Noise(vec3(std::cos(an), std::sin(an), 0) * 4.5f, s) - 0.5f) + 0.12f * rr * std::sin(an * 9.0f + (float)(s % 7u));
        return vec3(c.x + q.x * jag, p.y - 0.16f * h * rr * rr * (1.0f + std::sin(an * 9.0f + (float)(s % 7u))), c.z + q.y * jag);
      };
      a.Loft({{y + 0.10f * h, r * 0.20f, r * 0.20f, c.x, c.z}, {y - 0.04f * h, r * 0.72f, r * 0.72f, c.x, c.z}, {y - 0.02f * h, r, r, c.x, c.z}, {y + 0.10f * h, r * 0.86f, r * 0.86f, c.x, c.z}, {y + 0.42f * h, r * 0.48f, r * 0.48f, c.x, c.z}, {y + h, r * 0.03f, r * 0.03f, c.x, c.z}}, 36, false, false);
      a.warp = nullptr;
    }
    return;
  }
  const int branches = b.p.I("branches");
  std::vector<vec3> tips;
  for (int i = 0; i < branches; ++i) {
    const float t = glm::mix(0.46f, 0.92f, ((float)i + b.rng()) / (float)branches);
    const float an = (float)i * 2.399f + b.rng.Signed(0.5f), len = C * b.rng.Range(0.65f, 1.05f) * (1.15f - 0.5f * t), up = b.rng.Range(0.35f, 0.9f);
    const vec3 from = spine(t), dir(std::cos(an), 0, std::sin(an));
    std::vector<vec3> path;
    const float bend = b.rng.Signed(0.5f) * crooked;
    for (int k = 0; k <= 7; ++k) {
      const float u = (float)k / 7.0f;
      const float kink = style == "bare" ? 0.09f * len * crooked * (Noise(vec2(u * 6.0f, (float)i), b.seed) - 0.5f) : 0.0f;
      path.push_back(from + dir * (len * u) + vec3(-dir.z, 0, dir.x) * (bend * len * u * u + kink) + vec3(0, len * up * (u - 0.25f * u * u) + kink, 0));
    }
    const float r0 = thickness(t) * 0.55f;
    a.Begin("branches", bark);
    a.Tube(path, r0, 9, true, r0 * 0.16f);
    tips.push_back(path.back());
    const int twigs = style == "bare" ? 5 : 2;
    for (int k = 0; k < twigs; ++k) {
      const size_t at = (size_t)b.rng.Int(2, 6);
      const vec3 f = path[at], d2 = glm::normalize(path[at + 1] - path[at] + vec3(b.rng.Signed(0.35f), b.rng.Range(0, 0.35f), b.rng.Signed(0.35f)) * 0.7f);
      const float l2 = len * b.rng.Range(0.25f, 0.5f), r1 = r0 * glm::mix(1.0f, 0.16f, (float)at / 7.0f) * 0.6f;
      const vec3 side(b.rng.Signed(0.2f), b.rng.Signed(0.15f), b.rng.Signed(0.2f));
      const vec3 m = f + d2 * l2 * 0.5f + side * l2, e = f + d2 * l2 + side * l2 * (style == "bare" ? -0.6f : 0.4f);
      a.Tube({f, glm::mix(f, m, 0.55f), m, glm::mix(m, e, 0.5f), e}, r1, 7, true, r1 * 0.2f);
      tips.push_back(e);
    }
  }
  if (style == "bare")
    return;
  tips.push_back(spine(1.0f));
  for (size_t i = 0; i < tips.size(); ++i) {
    const bool big = i % 3 == 0 || i + 1 == tips.size();
    const float r = C * (big ? b.rng.Range(0.36f, 0.50f) : b.rng.Range(0.22f, 0.34f));
    Surface s = Vary(leaves, b.rng, 0.07f);
    a.Begin("foliage", s);
    a.Blob(tips[i] + vec3(0, r * 0.2f, 0), {r, r * b.rng.Range(0.68f, 0.85f), r}, 0.75f, b.rng.Next(), 9);
  }
  const vec3 mid = spine(0.95f);
  a.Begin("foliage", Vary(leaves, b.rng, 0.05f));
  a.Blob(mid, vec3(C * 0.62f, C * 0.5f, C * 0.62f), 0.8f, b.rng.Next(), 12);
}

void BuildRock(Build &b) {
  Assembly &a = b.a;
  const vec3 r = vec3(b.p.F("width"), b.p.F("height"), b.p.F("depth")) * 0.5f;
  const float rough = b.p.F("rough");
  Surface stone = S(Mat::Stone, b.p.C("color"));
  stone.moss = b.p.F("moss");
  const uint32_t s = b.rng.Next();
  a.Begin("rock", stone);
  // Chop flat faces and ledges into the blob, then sit it on the ground.
  std::array<glm::vec4, 7> cuts;
  for (auto &c : cuts) {
    const vec3 n = glm::normalize(vec3(b.rng.Signed(1), b.rng.Range(-0.25f, 1), b.rng.Signed(1)));
    c = glm::vec4(n, b.rng.Range(0.62f, 0.95f));
  }
  a.warp = [=](const vec3 &p) {
    vec3 u = (p - vec3(0, r.y * 0.8f, 0)) / r;
    for (const auto &c : cuts) {
      const float over = glm::dot(u, vec3(c)) - c.w;
      if (over > 0.0f)
        u -= vec3(c) * over * 0.86f;
    }
    const float ledge = (Noise(vec3(u.x * 1.3f, u.y * 7.0f, u.z * 1.3f), s) - 0.5f) * 0.10f * rough;
    vec3 q = vec3(u.x * (1.0f + ledge), u.y, u.z * (1.0f + ledge)) * r + vec3(0, r.y * 0.8f, 0);
    if (q.y < 0.0f)
      q.y *= 0.25f;
    return q;
  };
  a.Blob({0, r.y * 0.8f, 0}, r * 1.12f, rough * 0.9f, s, 22);
  a.warp = nullptr;
  for (int i = 0; i < b.p.I("pebbles"); ++i) {
    const float an = b.rng.Range(0, 6.28f), k = b.rng.Range(0.05f, 0.16f) * std::min(r.x, r.z) * 1.6f, d = b.rng.Range(1.02f, 1.5f);
    a.Begin("pebbles", Vary(stone, b.rng, 0.06f));
    a.Blob({std::cos(an) * r.x * d, k * 0.45f, std::sin(an) * r.z * d}, {k, k * 0.7f, k * b.rng.Range(0.7f, 1.0f)}, 0.5f, b.rng.Next(), 6);
  }
}
} // namespace

const std::vector<PropTypeInfo> &LibraryTypes() {
  static const std::vector<PropTypeInfo> types = MakeTypes();
  return types;
}

bool BuildProp(const std::string &type, const json &params, uint32_t seed, float wear, Assembly &out) {
  static const std::map<std::string, void (*)(Build &)> builders = {
      {"toilet", BuildToilet}, {"sink", BuildSink}, {"bookshelf", BuildBookshelf}, {"book", BuildBook}, {"book_stack", BuildBookStack}, {"wardrobe", BuildWardrobe},
      {"cabinet", BuildCabinet}, {"table", BuildTable}, {"chair", BuildChair}, {"school_desk", BuildSchoolDesk}, {"bed", BuildBed}, {"vase", BuildVase}, {"cup", BuildCup},
      {"trash_bin", BuildTrashBin}, {"crate", BuildCrate}, {"barrel", BuildBarrel}, {"shelf", BuildShelf}, {"door", BuildDoor}, {"bench", BuildBench}, {"lamp_post", BuildLampPost},
      {"pillar", BuildPillar}, {"stairs", BuildStairs}, {"fence", BuildFence}, {"tombstone", BuildTombstone}, {"archway", BuildArchway}, {"tree", BuildTree}, {"rock", BuildRock}};
  const auto it = builders.find(type);
  if (it == builders.end())
    return false;
  const uint32_t own = Hash(seed, HashText(type));
  Build b{out, {params}, Random(own), Saturate(wear), own};
  it->second(b);
  return true;
}

} // namespace ilmeee::envgen::detail
