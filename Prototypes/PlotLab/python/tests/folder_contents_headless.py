"""Typed folder/view operations use the same Document/Core commands as the GUI."""
import os
from pathlib import Path
from sst_plotlab import WorksheetSession, SavedTagView, TagFilter, TagComparison, FolderItemKind

s = WorksheetSession()
p = s.project
folder = s.folder_create("Measurements")
note = s.note_create("Lab note", folder_id=folder)
outside = s.note_create("Outside")
s.note_set_text(note, "Keep the original samples")
assert s.note_text(note) == "Keep the original samples"
p.define_tag("Review state")
p._native.tag_set(note, "Review state", "OK")
view = SavedTagView()
view.name = "Accepted"
view.folder_id = p.root.id
flt = TagFilter()
flt.key = "Review state"
flt.comparison = TagComparison.Equal
flt.value = "OK"
view.filter = flt
view_id = s.save_tag_view(view)
rows = s.folder_contents(view_id=view_id)
assert len(rows) == 1 and rows[0].id == note and rows[0].kind == FolderItemKind.Note
s.object_rename(note, "Renamed")
assert s.folder_contents(folder)[0].name == "Renamed"
p.undo()
assert s.folder_contents(folder)[0].name == "Lab note"
depth = s._session.undo_depth
s.objects_move([note, outside], folder)
assert s._session.undo_depth == depth + 1 and len(s.folder_contents(folder)) == 2
p.undo()
assert len(s.folder_contents(folder)) == 1
s.objects_delete([note, outside])
assert not s.folder_contents(view_id=view_id)
p.undo()
assert s.folder_contents(view_id=view_id)[0].id == note
p._native.tag_set(outside, "Review state", "OK")
assert len(s.folder_contents(view_id=view_id)) == 2
p.rename_tag("Review state", "Decision")
assert len(s.folder_contents(view_id=view_id)) == 2
s.enter_subproject(folder)
assert s.subproject_windows() == [note]
path = Path(os.environ["PLOTINT1_RUN"]) / "folders-headless.plotlab"
s._session.save(str(path))
loaded = WorksheetSession()
loaded._session.open(str(path))
assert loaded.saved_tag_views()[0].id == view_id
assert loaded.subproject_windows() == [note]
assert loaded.note_text(note) == "Keep the original samples"
loaded.project._native.tag_set(note, "Decision", "rejected")
assert [item.id for item in loaded.folder_contents(view_id=view_id)] == [outside]
loaded.enter_subproject()
assert set(loaded.subproject_windows()) == {note, outside}
print("plfolder1 typed Python parity passed", flush=True)
