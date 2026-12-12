"""Link-set masks through the embedded native document; run with --worksheet-script."""
from sst_plotlab import WorksheetSession

s = WorksheetSession()
p = s.project
sheet = p.sheets.new("LinkMask")
a = sheet.add_column("A", [3., 1., 2.], units="", role="Y")
b = sheet.add_column("B", [30., 10., 20.], units="", role="Y")
c = sheet.add_column("C", [5., 6., 7.], units="", role="Y")
d = sheet.add_column("D", [8., 9., 10.], units="", role="Y")

sheet.link_sets.create("Set A", [a, b])
sheet.link_sets.create("Set B", [c])

# Masking row 0 of set A through the selected column must not touch set B or the unlinked column.
s.command(dict(action="mask", worksheet_id=sheet.id, column_ids=[a.id], row_from=0, row_to=1, masked=True, color_rgba=0xff0000ff))
assert a.mask[0] and b.mask[0]
assert not a.mask[1] and not b.mask[1]
assert not c.mask[0] and not d.mask[0]

p.undo()
assert not a.mask[0] and not b.mask[0]
p.redo()
assert a.mask[0] and b.mask[0]

# Unmasking inside set A leaves an unlinked column's own mask in place.
d.mask[2] = True
s.command(dict(action="mask", worksheet_id=sheet.id, column_ids=[a.id], row_from=0, row_to=1, masked=False))
assert not a.mask[0] and not b.mask[0]
assert d.mask[2] and not d.mask[0]
print("link mask headless passed", flush=True)
