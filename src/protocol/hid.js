// HID keyboard usages (USB HID Usage Tables, page 0x07), as sent by the
// keyboard side of ZID remotes.

const NAMES = {
	0x28: 'Enter',
	0x29: 'Escape',
	0x2a: 'Backspace',
	0x2b: 'Tab',
	0x2c: 'Space',
	0x2d: '-',
	0x2e: '=',
	0x2f: '[',
	0x30: ']',
	0x31: '\\',
	0x32: '#',
	0x33: ';',
	0x34: "'",
	0x35: '`',
	0x36: ',',
	0x37: '.',
	0x38: '/',
	0x39: 'Caps Lock',
	0x46: 'Print Screen',
	0x47: 'Scroll Lock',
	0x48: 'Pause',
	0x49: 'Insert',
	0x4a: 'Home',
	0x4b: 'Page Up',
	0x4c: 'Delete',
	0x4d: 'End',
	0x4e: 'Page Down',
	0x4f: 'Right',
	0x50: 'Left',
	0x51: 'Down',
	0x52: 'Up',
	0x64: '<',
	0x65: 'Menu',
};

const MODIFIERS = ['Ctrl', 'Shift', 'Alt', 'GUI', 'Right Ctrl', 'Right Shift', 'AltGr', 'Right GUI'];

export function hidKeyName(usage) {
	if (usage >= 0x04 && usage <= 0x1d) {
		return String.fromCharCode(0x41 + usage - 0x04);
	}
	if (usage >= 0x1e && usage <= 0x26) {
		return String(usage - 0x1d);
	}
	if (usage === 0x27) {
		return '0';
	}
	if (usage >= 0x3a && usage <= 0x45) {
		return `F${usage - 0x39}`;
	}
	return NAMES[usage] ?? null;
}

export function hidModifierNames(bits) {
	return MODIFIERS.filter((_, i) => bits & (1 << i));
}
