"""Example Python importer for lab .dat tables (documentation of the contract).

Format: line 1 = tab-separated triples name, value, unit (blank unit allowed, trailing tab);
line 2 = column names; line 3 = column units; then tab-separated numeric rows (CRLF accepted).

Use it: Import > Format > Parser = Python importer > Load script... (this file).
The built-in "Lab .dat" parser does the same natively and is the default choice; this file shows
how to write your own importer. Runs as a host import job with a time limit and cancel.
"""
import numpy as np


def import_file(path, options):
    with open(path, encoding='utf-8', newline='') as stream:
        lines = [line.rstrip('\r\n') for line in stream]
    # Keep blank units inside the triples; only trailing blanks (the tab at the end of the line) are dropped.
    triples = _strip_trailing_blanks(lines[0].split('\t'))
    triples += [''] * (-len(triples) % 3)
    metadata = [dict(name=triples[i], value=_number_or_text(triples[i + 1]), units=triples[i + 2])
                for i in range(0, len(triples), 3)]
    names = _strip_trailing_blanks(lines[1].split('\t'))
    units = lines[2].split('\t')
    rows = [[_float(value) for value in line.split('\t')] for line in lines[3:] if line.strip()]
    data = np.array(rows, dtype=np.float64)
    columns = [dict(name=name, units=units[i] if i < len(units) else '', role=2, numeric=True, values=data[:, i])
               for i, name in enumerate(names)]
    return dict(columns=columns, source={'decimal': '.'}, metadata=metadata)


def _strip_trailing_blanks(fields):
    while fields and fields[-1] == '':
        fields = fields[:-1]
    return fields


def _number_or_text(value):
    try:
        return float(value)
    except ValueError:
        return value


def _float(value):
    try:
        return float(value)
    except ValueError:
        return float('nan')
