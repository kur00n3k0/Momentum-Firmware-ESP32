"""The types of a program from its debug information, reduced to what matters for their layout

A type is a tuple:
    ("void",)  ("base", name, size)  ("enum", name, size, values)  ("pointer", type)
    ("typedef", name)  ("named", name)          look these up with Types.resolve()
    ("struct" or "union", name, size, ((field, offset, bits, type), ...))
    ("array", count, type)  ("function", result, (argument, ...))
    ("opaque", name)                            only declared
"""

from elftools.elf.elffile import ELFFile

QUALIFIERS = {
    "DW_TAG_const_type",
    "DW_TAG_volatile_type",
    "DW_TAG_restrict_type",
    "DW_TAG_atomic_type",
}
RECORDS = {
    "DW_TAG_structure_type": "struct",
    "DW_TAG_union_type": "union",
    "DW_TAG_class_type": "struct",
}


def attribute(die, name, default=None):
    value = die.attributes.get(name)
    return default if value is None else value.value


def name_of(die):
    value = attribute(die, "DW_AT_name")
    return value.decode() if value else None


class Types:
    def __init__(self, path):
        self.typedefs = {}
        self.records = {}
        self.files = {}  # name of a structure: file that defines it
        with open(path, "rb") as file:
            dwarf = ELFFile(file).get_dwarf_info()
            for unit in dwarf.iter_CUs():
                self._read_unit(dwarf, unit)

    def resolve(self, kind):
        while kind[0] in ("typedef", "named"):
            table = self.typedefs if kind[0] == "typedef" else self.records
            if kind[1] not in table:
                return ("opaque", kind[1])
            kind = table[kind[1]]
        return kind

    def size(self, kind):
        kind = self.resolve(kind)
        if kind[0] == "pointer":
            return 4
        if kind[0] == "array":
            return kind[1] * self.size(kind[2])
        return kind[2] if kind[0] in ("base", "enum", "struct", "union") else 0

    def _read_unit(self, dwarf, unit):
        lines = None
        for die in unit.get_top_DIE().iter_children():
            name = name_of(die)
            if not name:
                continue
            if die.tag == "DW_TAG_typedef":
                known = self.typedefs.get(name)
                if known is None or known[0] == "named" and known[1] not in self.records:
                    self.typedefs[name] = self._type(self._target(die))
            elif die.tag in RECORDS and "DW_AT_declaration" not in die.attributes:
                if name in self.records:
                    continue
                self.records[name] = self._record(die)
                if lines is None:
                    lines = dwarf.line_program_for_CU(unit)
                index = attribute(die, "DW_AT_decl_file", 0)
                entries = lines.header["file_entry"] if lines else []
                if lines and lines.header["version"] < 5:
                    index -= 1
                if 0 <= index < len(entries):
                    self.files[name] = entries[index].name.decode()

    @staticmethod
    def _target(die):
        if "DW_AT_type" not in die.attributes:
            return None
        return die.get_DIE_from_attribute("DW_AT_type")

    def _type(self, die):
        while die is not None and die.tag in QUALIFIERS:
            die = self._target(die)
        if die is None:
            return ("void",)
        name = name_of(die)
        if die.tag == "DW_TAG_typedef":
            return ("typedef", name)
        if die.tag == "DW_TAG_pointer_type":
            return ("pointer", self._type(self._target(die)))
        if die.tag == "DW_TAG_base_type":
            return ("base", name, attribute(die, "DW_AT_byte_size"))
        if die.tag == "DW_TAG_enumeration_type":
            values = tuple(
                (name_of(child), attribute(child, "DW_AT_const_value"))
                for child in die.iter_children()
                if child.tag == "DW_TAG_enumerator"
            )
            return ("enum", name, attribute(die, "DW_AT_byte_size", 4), values)
        if die.tag in RECORDS:
            return ("named", name) if name else self._record(die)
        if die.tag == "DW_TAG_array_type":
            count = 1
            for child in die.iter_children():
                if child.tag == "DW_TAG_subrange_type":
                    top = attribute(child, "DW_AT_upper_bound")
                    if isinstance(top, int):
                        count *= top + 1
                    else:
                        length = attribute(child, "DW_AT_count", 0)
                        count *= length if isinstance(length, int) else 0
            return ("array", count, self._type(self._target(die)))
        if die.tag == "DW_TAG_subroutine_type":
            arguments = [
                self._type(self._target(child))
                for child in die.iter_children()
                if child.tag == "DW_TAG_formal_parameter"
            ]
            return ("function", self._type(self._target(die)), tuple(arguments))
        return ("opaque", name)

    def _record(self, die):
        fields = []
        for child in die.iter_children():
            if child.tag != "DW_TAG_member":
                continue
            offset = attribute(child, "DW_AT_data_member_location", 0)
            bits = None
            width = attribute(child, "DW_AT_bit_size")
            if width:
                start = attribute(child, "DW_AT_data_bit_offset")
                if start is None:  # DWARF 3 counts from the top of a storage unit
                    unit = attribute(child, "DW_AT_byte_size")
                    if unit is None:
                        unit = self.size(self._type(self._target(child)))
                    start = 8 * (offset + unit) - attribute(child, "DW_AT_bit_offset") - width
                bits = (start, width)
                offset = start // 8
            fields.append((name_of(child), offset, bits, self._type(self._target(child))))
        return (RECORDS[die.tag], name_of(die), attribute(die, "DW_AT_byte_size", 0), tuple(fields))
