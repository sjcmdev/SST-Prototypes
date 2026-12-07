import sys
from pathlib import Path
import numpy as np
import pytest
root = Path(__file__).resolve().parents[4]
sys.path[:0] = [str(root/'Prototypes/JFM/python'), str(root/'Core/ScientificRuntime/Python')]
from jfm_import.common import ParseOptions, make_curve

@pytest.mark.parametrize('name', ['T', 'temperature_K'])
def test_temperature_override(name):
    curve = make_curve('sample_345_T280K.dat', 'dat', np.array([[0.,-1.],[1.,1.]]), [{'name':'V','role':'voltage'},{'name':'I','role':'current'}], [], [], ParseOptions(custom_variables=[{'name':name,'source':'stem','token_index':1}]))
    assert curve['metadata']['temperature_K'] == 345
    assert curve['metadata']['T'] == 345
    assert curve['metadata']['temperature_source'] == 'custom'
    assert curve['metadata']['variable_source.'+name] == 'custom'


def test_builtin_override():
    curve = make_curve('sample_345_T280K.dat', 'dat', np.array([[0.,-1.],[1.,1.]]), [], [], [], ParseOptions(custom_variables=[{'name':'folder','source':'stem','token_index':0}], name_pattern='{folder}'))
    assert curve['name'] == 'sample'
    assert curve['metadata']['variable_source.folder'] == 'custom'

@pytest.mark.parametrize('value', ['nan','-5','garbage','0'])
def test_invalid_override(value):
    with pytest.raises(ValueError, match='Invalid custom temperature'):
        make_curve(value+'.dat','dat',np.array([[0.,0.],[1.,1.]]),[],[],[],ParseOptions(custom_variables=[{'name':'T','source':'stem'}]))


@pytest.mark.parametrize('name,value', [('T', 'nan'), ('T', '-5'), ('T', '0'), ('temperature_K', 'label')])
def test_invalid_physical_override_does_not_fall_back_to_detected_temperature(name, value):
    with pytest.raises(ValueError, match='Invalid custom temperature'):
        make_curve(value+'_T300K.dat','dat',np.array([[0.,0.],[1.,1.]]),[],[],[],ParseOptions(custom_variables=[{'name':name,'source':'stem','token_index':0}]))
