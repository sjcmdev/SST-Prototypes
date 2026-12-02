import numpy as np
def parse(path, options):
    return {'parser': 'custom', 'warnings': [], 'curves': [{
        'name': 'custom_curve', 'measurement': 'IV',
        'columns': [{'name': 'V', 'unit': 'V', 'role': 'voltage'}, {'name': 'I', 'unit': 'A', 'role': 'current'}],
        'data': np.asarray([[0.0, 1.0], [1.0, 2.0]]),
        'sweep': {'direction': 'increasing', 'v_start': 0.0, 'v_stop': 1.0, 'n_points': 2},
        'metadata': {'temperature_source': 'missing'}, 'warnings': []
    }]}
