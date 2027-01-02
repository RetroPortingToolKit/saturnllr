"""Every field of every saved struct has a decision in a saved-state table, and no pointer is saved."""
from pathlib import Path
import re
import unittest

ROOT=Path(__file__).resolve().parents[2]
TABLES=[ROOT/'engine/save_state.c',ROOT/'engine/machine.c']
HEADERS=[*sorted((ROOT/'engine').glob('*.h')),*sorted((ROOT/'include/saturnllr').glob('*.h')),
         *sorted((ROOT/'external/sh2-recomp-core/include/sh2_recomp').glob('*.h')),
         ROOT/'external/m68k-recomp-core/runtime/m68k_step.h',ROOT/'engine/machine.c']
NUMBERS={'bool','char','int','unsigned','float','double','size_t',*(f'{sign}int{bits}_t' for sign in ('','u') for bits in (8,16,32,64))}


def code(path):
    text=path.read_text(encoding='utf-8')
    text=re.sub(r'/\*.*?\*/',' ',text,flags=re.S)
    return re.sub(r'//[^\n]*','',text)


def members(body):
    """The name and type of each field. The fields of all build options count, so an option cannot hide one."""
    found={}
    body=re.sub(r'^[ \t]*#(?:[^\n]*\\\n)*[^\n]*','',body,flags=re.M)
    for declaration in filter(None,(' '.join(part.split()) for part in body.split(';'))):
        function=re.search(r'\(\s*\*\s*(?:const\s+)?(\w+)\s*(?:\[[^]]*\])?\s*\)\s*\(',declaration)
        if function:
            found.setdefault(function.group(1),set()).add('*')
            continue
        kind,names=re.match(r'((?:const |struct |volatile )*\w+)(.*)',declaration).groups()
        for name in re.sub(r'\[[^]]*\]','',names).split(','):
            field=re.search(r'(\w+)\s*$',name).group(1)
            found.setdefault(field,set()).add('*' if '*' in name else kind.replace('const ','').replace('struct ','').strip())
    return found


def structs():
    found,enums={},set()
    for path in HEADERS:
        text=code(path)
        for match in re.finditer(r'\b(?:typedef\s+)?(struct|enum)\s*(\w*)\s*\{',text):
            depth,at=1,match.end()
            while depth:
                depth+={'{':1,'}':-1}.get(text[at],0)
                at+=1
            name=re.match(r'\s*(\w*)',text[at:]).group(1) or match.group(2)
            if match.group(1)=='enum': enums.add(name)
            elif name: found[name]=text[match.end():at-1]
    return found,enums


def tables():
    found={}
    for path in TABLES:
        text=code(path)
        for match in re.finditer(r'#define T (\w+)\n(.*?)#undef T',text,flags=re.S):
            for body in re.findall(r'SaturnStateField \w+\[\] = \{(.*?)\n?\};',match.group(2),flags=re.S):
                for decision,field in re.findall(r'\b(SAVED|STRUCT|KEPT|REBUILT|ELSEWHERE)\((\w+)',body):
                    found.setdefault(match.group(1),{}).setdefault(field,set()).add(decision)
    return found


class SavedState(unittest.TestCase):
    def setUp(self):
        self.structs,self.enums=structs()
        self.tables=tables()
        self.structs={name:members(self.structs[name]) for name in self.tables}

    def test_every_field_has_a_decision(self):
        self.assertGreater(len(self.tables),30)
        for name,table in self.tables.items():
            with self.subTest(struct=name):
                self.assertEqual(sorted(self.structs[name]),sorted(table),
                                 f'Give each field of {name} a decision in its saved-state table')

    def test_only_numbers_are_saved(self):
        for name,table in self.tables.items():
            for field,decisions in table.items():
                for kind in self.structs[name][field]:
                    with self.subTest(field=f'{name}.{field}'):
                        if kind=='*': self.assertTrue(decisions-{'SAVED','STRUCT'},'A host address cannot be saved')
                        elif 'SAVED' in decisions and len(self.structs[name][field])==1:
                            self.assertIn(kind,NUMBERS|self.enums,'Save a struct by a table of its own: STRUCT')
                        if 'STRUCT' in decisions: self.assertIn(kind,self.tables)

    def test_an_unlisted_field_is_found(self):
        self.assertEqual(members('int a, b[4];\n#ifdef X\nconst struct Y *c;\n#endif\nvoid (*d)(void *, int);'),
                         {'a':{'int'},'b':{'int'},'c':{'*'},'d':{'*'}})


if __name__=='__main__': unittest.main()
