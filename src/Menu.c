/* -*- tab-width: 4; c-basic-offset: 4 -*- vim: set ts=4 sw=4: */
/* SPDX-License-Identifier: GPL-2.0-or-later */

/*******************************************************************************
*
*	Draw and run the menu with QuickDraw, before any System loads.
*
*	We set up our own QuickDraw globals (RunWithQD) and a port on the screen,
*	and read events with the ROM's Event Manager, as SCSIFakePatch's BootCodeC
*	does.
*
*******************************************************************************/

#include "Picker.h"
#include "SCSI.h"
#include "artwork.h"

#define kRowHeight		18
#define kBoxWidth		400
#define kLogoTop		8		/* Space above the logo */
#define kLogoSpace		(kLogoTop + kLogoHeight + 6)
#define kTitleHeight	24
#define kButtonsHeight	40
#define kButtonWidth	80		/* Minimum, buttons grow to fit their title */
#define kButtonMargin	12		/* On each side of the title */
#define kButtonHeight	20
#define kRowInset		3
#define kFrame			4		/* Width of the frame around the box */
#define kArrowWidth		11		/* Scroll arrows, when some rows don't fit */
#define kArrowHeight	6
#define kScrollTicks	6		/* Scroll by a row this often while the user holds an arrow */
#define kFlashTicks		8		/* Flash a button this long */
#define kDoubleClick	30		/* Ticks, if DoubleTime isn't valid yet */
#define kAutoStepTicks	120		/* Tests: move the selection every 2 seconds */
#define kWatchTicks		30		/* Check for new or ejected disks this often */
#define kGeneva			3		/* Font number. The SE and later have it in ROM */
#define kTextSize		9

/* Characters, when the ROM translates keys (SE and later) */
#define kChar_Enter		0x03
#define kChar_Ellipsis	0xC9
#define kChar_Return	0x0D
#define kChar_Esc		0x1B
#define kChar_Space		0x20
#define kChar_Up		0x1E
#define kChar_Down		0x1F

/* Key codes, when nothing translates them (Mac Plus) */
#define kKey_Return		0x24
#define kKey_Enter		0x4C
#define kKey_Esc		0x35
#define kKey_Up			0x7E
#define kKey_Down		0x7D
#define kKey_PlusUp		0x4D		/* Mac Plus keyboard arrows */
#define kKey_PlusDown	0x48
#define kKey_PlusEnter	0x34		/* Enter on the Mac Plus keyboard, next to the space bar */
#define kKey_Tab		0x30		/* Next row, or previous with Shift (the M0110 has no arrows) */
#define kKey_Delete		0x33		/* Same as Esc, which Mac Plus keyboards lack */
#define kKey_Space		0x31
#define kKey_R			0x0F

#define kBootTitle		"\pBoot Selected"
#define kRescanTitle	"\pRescan"
#define kDefaultHint	"\pSpace: set as default"
#define kDotColumn		18			/* Width of the column with the dot, left of the icon */
#define kLabelColumn	(kDotColumn + kIconSize + 4)	/* Starts after the icon */
#define kNameColumn		(kLabelColumn + 50)
#define kNameGap		8		/* Minimum space between the name and the text at the right */
#define kDotSize		7

typedef struct MenuState
{
	GrafPort	port;
	Rect		frame;			/* The whole dialog with its frame, to erase it later */
	Rect		box;
	Rect		list;
	Rect		bootButton;		/* "Boot Selected", the default button */
	Rect		rescanButton;	/* "Rescan", empty in ImmediateMode */
	Rect		upArrow;		/* Empty if all the rows fit */
	Rect		downArrow;
	short		top;			/* First visible row */
	short		rows;			/* Number of visible rows */
	short		selected;
	short		first;			/* Initial selection. Esc boots it if there is no default */
	short		lastRow;		/* Last row that the user clicked, to detect a double-click */
	short		autoChoice;		/* Tests: volume to select and boot, or -1 */
	Boolean		geneva;			/* The ROM has Geneva 9 */
	Boolean		hintShown;		/* The menu shows kDefaultHint */

} MenuState;

/*
 * Align this: QuickDraw reads patterns as words, and the 68000 can't read
 * words at odd addresses
 */
static const Pattern	gGray __attribute__((aligned(2))) = { { 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55 } };

#pragma parameter InitEvents(__D0)
pascal void		InitEvents(short numEvents) = { 0xA06D };

static void AppendStr(Str255 s, const char *c)
{
	while (*c && s[0] < 255)
		s[++s[0]] = *c++;
}

static void AppendNumber(Str255 s, unsigned short n)
{
	if (n >= 10)
		AppendNumber(s, n / 10);
	s[++s[0]] = '0' + n % 10;
}

/*
 * Use Geneva 9 if the ROM has it, else Chicago (Mac Plus).
 */
static void SetTextFont(MenuState *m)
{
	TextFont(m->geneva ? kGeneva : 0);
	TextSize(m->geneva ? kTextSize : 0);
}

static short FindNextEnabled(short from, short step)
{
	short	i;

	for (i = from + step; i >= 0 && i < gPicker.volumeCount; i += step)
		if (gPicker.volumes[i].enabled)
			return i;
	return -1;
}

/*
 * Find the volume to select first: a bootable floppy, as the ROM boots these
 * first, else the PRAM default, else the first volume.
 */
static short FindFirstSelection(void)
{
	short	i;

	for (i = 0; i < gPicker.volumeCount; i++)
		if (gPicker.volumes[i].enabled && !InMode(kImmediateMode)
				&& gPicker.volumes[i].drive->dQRefNum == kSonyRefNum)
			return i;
	i = gPicker.defaultIndex;
	if (i < 0 || !gPicker.volumes[i].enabled)
		i = FindNextEnabled(-1, 1);
	return i;
}

#if kHasDeferredMenu

static short CountBootableFloppies(void)
{
	short	i, n;

	n = 0;
	for (i = 0; i < gPicker.volumeCount; i++)
		if (gPicker.volumes[i].enabled && gPicker.volumes[i].drive->dQRefNum == kSonyRefNum)
			n++;
	return n;
}

#endif

/*
 * Draw an icon (kIcon..., from artwork.h) at h, v.
 */
static void DrawIcon(MenuState *m, short icon, short h, short v)
{
	BitMap	map;
	Rect	dst;

	map.baseAddr = (Ptr)gIcons[icon];
	map.rowBytes = kIconSize / 8;
	SetRect(&map.bounds, 0, 0, kIconSize, kIconSize);
	SetRect(&dst, h, v, h + kIconSize, v + kIconSize);
	CopyBits(&map, &m->port.portBits, &map.bounds, &dst, srcCopy, NULL);
}

/*
 * Draw the logo at the top of the menu.
 */
static void DrawLogo(MenuState *m)
{
	BitMap	logo;
	Rect	r;

	logo.baseAddr = (Ptr)gLogoBits;
	logo.rowBytes = kLogoRowBytes;
	SetRect(&logo.bounds, 0, 0, kLogoWidth, kLogoHeight);
	r = logo.bounds;
	OffsetRect(&r, (m->box.left + m->box.right - kLogoWidth) / 2, m->box.top + kLogoTop);
	CopyBits(&logo, &m->port.portBits, &logo.bounds, &r, srcCopy, NULL);
}

static short GetButtonWidth(ConstStr255Param title)
{
	short	width;

	width = StringWidth(title) + 2 * kButtonMargin;
	if (width < kButtonWidth)
		width = kButtonWidth;
	return width;
}

/*
 * Draw a push button as the System does (CDEF 0). The default button also
 * gets the outline that the Dialog Manager documentation shows, and is grey
 * when there is nothing to boot.
 */
static void DrawButton(MenuState *m, Rect *r, ConstStr255Param title, Boolean isDefault)
{
	Rect		outline;
	FontInfo	info;
	short		oval, line;

	TextFont(0);
	TextSize(0);
	oval = (r->bottom - r->top) / 2;
	if (isDefault)
	{
		outline = *r;
		InsetRect(&outline, -4, -4);
		EraseRoundRect(&outline, 16, 16);
	}
	EraseRoundRect(r, oval, oval);
	GetFontInfo(&info);
	line = info.ascent + info.descent + info.leading;
	MoveTo(r->left + (r->right - r->left - StringWidth(title)) / 2,
		   r->bottom - (r->bottom - r->top - line) / 2 - info.descent - info.leading);
	DrawString(title);
	FrameRoundRect(r, oval, oval);
	if (isDefault)
	{
		outline = *r;
		InsetRect(&outline, -4, -4);
		PenSize(3, 3);
		FrameRoundRect(&outline, 16, 16);
		PenSize(1, 1);
		if (m->selected < 0)
		{
			outline = *r;
			InsetRect(&outline, 1, 3);
			PenPat(&gGray);
			PenMode(patBic);
			PaintRect(&outline);
			PenNormal();
		}
	}
}

static void InvertButton(Rect *r)
{
	short	oval;

	oval = (r->bottom - r->top) / 2;
	InvertRoundRect(r, oval, oval);
}

/*
 * Track the mouse in a button. Return true if the user releases it inside.
 */
static Boolean TrackButton(Rect *r)
{
	Point	pt;
	Boolean	in, wasIn;

	InvertButton(r);
	wasIn = true;
	while (StillDown())
	{
		GetMouse(&pt);
		in = PtInRect(pt, r);
		if (in != wasIn)
		{
			InvertButton(r);
			wasIn = in;
		}
	}
	if (wasIn)
		InvertButton(r);
	return wasIn;
}

/*
 * Flash a button when the user presses its key instead.
 */
static void FlashButton(Rect *r)
{
	long	start;

	/* Don't call Delay(): gcc can turn it into a call to Retro68's runtime,
	 * which we don't link
	 */
	InvertButton(r);
	start = TickCount();
	while (TickCount() - start < kFlashTicks)
		;
	InvertButton(r);
}

static void GetRowRect(MenuState *m, short i, Rect *r)
{
	/* Stay clear of the frame's inner line */
	SetRect(r, m->list.left + kRowInset, m->list.top + (i - m->top) * kRowHeight,
				m->list.right - kRowInset, m->list.top + (i - m->top + 1) * kRowHeight);
}

static Boolean IsRowVisible(MenuState *m, short i)
{
	return i >= m->top && i < m->top + m->rows;
}

static void DrawRow(MenuState *m, unsigned short i)
{
	BootVolume	*v;
	Rect		r, dot;
	Str255		s;
	short		room;

	if (!IsRowVisible(m, i))
		return;
	v = &gPicker.volumes[i];
	GetRowRect(m, i, &r);
	EraseRect(&r);
	SetTextFont(m);

	s[0] = 0;
	if (v->labelID >= 0)
	{
		AppendStr(s, "ID ");
		if (SCSIHasManyBuses())
		{
			AppendNumber(s, v->labelBus);
			AppendStr(s, ":");
		}
		AppendNumber(s, v->labelID);
	}
	else if (v->icon == kIconFloppy)
		AppendStr(s, "Floppy");
	else if (v->icon == kIconHD20)
		AppendStr(s, "HD20");
	else
	{
		/* Show the drive number if we don't know the device */
		AppendStr(s, "Drv ");
		AppendNumber(s, v->drive->dQDrive);
	}
	if (i == gPicker.defaultIndex)
	{
		SetRect(&dot, 0, 0, kDotSize, kDotSize);
		OffsetRect(&dot, r.left + (kDotColumn - kDotSize) / 2,
						 (r.top + r.bottom - kDotSize) / 2);
		PaintOval(&dot);
	}
	DrawIcon(m, v->icon, r.left + kDotColumn, (r.top + r.bottom - kIconSize) / 2);
	MoveTo(r.left + kLabelColumn, r.bottom - 5);
	DrawString(s);

	s[0] = 0;
	if (v->kind == kVolHFSPlus)
		AppendStr(s, "HFS+  ");
	else if (v->kind == kVolOther)
		AppendStr(s, "not HFS  ");
	else if (!v->hasBootBlocks)
		AppendStr(s, "no System  ");
	BlockMove(v->product, s + s[0] + 1, 16);
	s[0] += 16;
	while (s[0] > 0 && s[s[0]] <= ' ')
		s[0]--;
	room = r.right - 10 - StringWidth(s);
	MoveTo(room, r.bottom - 5);
	DrawString(s);

	/* Shorten the name with an ellipsis if it doesn't fit */
	room -= r.left + kNameColumn + kNameGap;
	s[0] = 0;
	AppendStr(s, "(no name)");
	if (v->name[0] != 0)
		BlockMove(v->name, s, v->name[0] + 1);
	while (StringWidth(s) > room && s[0] > 1)
		s[--s[0]] = kChar_Ellipsis;
	MoveTo(r.left + kNameColumn, r.bottom - 5);
	DrawString(s);

	if (!v->enabled)
	{
		PenPat(&gGray);
		PenMode(patBic);
		PaintRect(&r);
		PenNormal();
	}
	else if (i == m->selected)
		InvertRect(&r);
}

/*
 * Invert a row to select or deselect it. Only use this on enabled rows, as
 * the grey over disabled ones doesn't invert properly.
 */
static void InvertRow(MenuState *m, short i)
{
	Rect	r;

	if (!IsRowVisible(m, i))
		return;
	GetRowRect(m, i, &r);
	InvertRect(&r);
}

/*
 * Draw a scroll arrow in the middle of r. Use grey if there are no more rows
 * that way.
 */
static void DrawArrow(Rect *r, Boolean up, Boolean more)
{
	short	i, h, v;

	h = (r->left + r->right) / 2;
	v = (r->top + r->bottom - kArrowHeight) / 2;
	EraseRect(r);
	if (!more)
		PenPat(&gGray);
	for (i = 0; i < kArrowHeight; i++)
	{
		MoveTo(h - i, up ? v + i : v + kArrowHeight - 1 - i);
		LineTo(h + i, up ? v + i : v + kArrowHeight - 1 - i);
	}
	PenNormal();
}

static void DrawArrows(MenuState *m)
{
	DrawArrow(&m->upArrow, true, m->top > 0);
	DrawArrow(&m->downArrow, false, m->top + m->rows < gPicker.volumeCount);
}

/*
 * Show what Space does while it can make the selection the default. Erase
 * this otherwise, for example on a floppy.
 */
static void DrawHint(MenuState *m)
{
	Rect	r;

	if (CanBeDefault(m->selected) == m->hintShown)
		return;
	m->hintShown = !m->hintShown;
	SetTextFont(m);
	SetRect(&r, m->box.left + 14, m->bootButton.top,
				m->box.left + 14 + StringWidth(kDefaultHint), m->bootButton.bottom);
	EraseRect(&r);
	if (m->hintShown)
	{
		MoveTo(r.left, r.bottom - 6);
		DrawString(kDefaultHint);
	}
}

static void DrawMenu(MenuState *m)
{
	Rect	screen, r;
	short	height, room, i;
	Str255	s;

	/* Show as many rows as fit on the screen, including the selection */
	screen = m->port.portRect;
	height = kLogoSpace + kTitleHeight + kButtonsHeight;
	room = screen.bottom - screen.top - height - 2 * kFrame;
	room /= (short)kRowHeight;
	m->rows = gPicker.volumeCount;
	if (m->rows > room)
		m->rows = room - 1;				/* Leave a line for the down arrow */
	m->top = 0;
	if (m->selected >= m->rows)
		m->top = m->selected - m->rows + 1;
	if (m->rows < gPicker.volumeCount)
		height += room * kRowHeight;
	else
		height += (m->rows > 0 ? m->rows : 1) * kRowHeight;
	SetRect(&m->box, 0, 0, kBoxWidth, height);
	OffsetRect(&m->box, (screen.right - screen.left - kBoxWidth) / 2,
						(screen.bottom - screen.top - height) / 2);
	m->list = m->box;
	m->list.top += kLogoSpace + kTitleHeight;
	m->list.bottom -= kButtonsHeight;

	/* Put the buttons at the bottom right, the default one last */
	TextFont(0);
	TextSize(0);
	SetRect(&m->bootButton, 0, 0, GetButtonWidth(kBootTitle), kButtonHeight);
	OffsetRect(&m->bootButton, m->box.right - 14 - GetButtonWidth(kBootTitle),
								m->box.bottom - 10 - kButtonHeight);
	SetRect(&m->rescanButton, 0, 0, 0, 0);
	if (!InMode(kImmediateMode))
	{
		SetRect(&m->rescanButton, 0, 0, GetButtonWidth(kRescanTitle), kButtonHeight);
		OffsetRect(&m->rescanButton, m->bootButton.left - 16 - GetButtonWidth(kRescanTitle),
									 m->bootButton.top);
	}

	/* Draw the frame of a dialog box */
	r = m->box;
	InsetRect(&r, -kFrame, -kFrame);
	m->frame = r;
	EraseRect(&r);
	FrameRect(&r);
	InsetRect(&r, 3, 3);
	PenSize(2, 2);
	FrameRect(&r);
	PenSize(1, 1);

	DrawLogo(m);
	SetTextFont(m);
	s[0] = 0;
	AppendStr(s, "v" kVersionString);
	MoveTo(m->box.right - 8 - StringWidth(s), m->box.top + 16);
	DrawString(s);
	/* Use bold for Geneva only, as Chicago already looks bold */
	if (m->geneva)
		TextFace(bold);
	MoveTo(m->box.left + 10, m->box.top + kLogoSpace + 16);
	DrawString("\pStart up from:");
	TextFace(0);

	if (gPicker.volumeCount == 0)
	{
		MoveTo(m->list.left + 20, m->list.top + 13);
		DrawString("\pNo startup volume found");
	}
	for (i = 0; i < gPicker.volumeCount; i++)
		DrawRow(m, i);

	SetRect(&m->upArrow, 0, 0, 0, 0);
	m->downArrow = m->upArrow;
	if (m->rows < gPicker.volumeCount)
	{
		/* Put them at the right, above the first row and on the last line */
		SetRect(&m->upArrow, 0, 0, kArrowWidth + 8, kArrowHeight + 10);
		OffsetRect(&m->upArrow, m->box.right - 8 - (kArrowWidth + 8),
								m->list.top - (kArrowHeight + 10));
		m->downArrow = m->upArrow;
		OffsetRect(&m->downArrow, 0, m->list.bottom - m->downArrow.bottom);
		DrawArrows(m);
	}

	m->hintShown = false;
	DrawHint(m);
	if (!InMode(kImmediateMode))
		DrawButton(m, &m->rescanButton, kRescanTitle, false);
	DrawButton(m, &m->bootButton, kBootTitle, true);
}

static void ScrollBy(MenuState *m, short rows)
{
	short	top, i;

	top = m->top + rows;
	if (top > gPicker.volumeCount - m->rows)
		top = gPicker.volumeCount - m->rows;
	if (top < 0)
		top = 0;
	if (top == m->top)
		return;
	m->top = top;
	for (i = top; i < top + m->rows; i++)
		DrawRow(m, i);
	DrawArrows(m);
}

/*
 * Scroll to make row i visible. Return true if this redraws the list.
 */
static Boolean ScrollTo(MenuState *m, short i)
{
	if (IsRowVisible(m, i))
		return false;
	ScrollBy(m, i < m->top ? i - m->top : i - (m->top + m->rows - 1));
	return true;
}

static void MoveSelection(MenuState *m, short i)
{
	short	old;
	
	if (i < 0 || i == m->selected)
		return;
	old = m->selected;
	m->selected = i;
	DrawHint(m);
	if (ScrollTo(m, i))
		return;
	InvertRow(m, old);
	InvertRow(m, i);
}

/*
 * Make volume i the default and move the dot.
 */
static void SetDefault(MenuState *m, short i)
{
	short	old;

	old = gPicker.defaultIndex;
	MakeDefault(i);
	DrawRow(m, old);
	DrawRow(m, gPicker.defaultIndex);
}

#if kHasDeferredMenu

/*
 * Show our own watch cursor, as ROMs before the IIci don't have one.
 */
void ShowWatchCursor(void)
{
	SetCursor((Cursor *)&gWatchCursor);
}

/*
 * Read the drives again and redraw the menu, as its size can change. Keep the
 * selection unless its drive is gone or a bootable floppy appears.
 */
static void Rescan(MenuState *m, Boolean readSlowDrives)
{
	DrvQElPtr	selected;
	short		i, floppies;

	selected = m->selected >= 0 ? gPicker.volumes[m->selected].drive : NULL;
	floppies = CountBootableFloppies();
	LogStr("Rescan\r");
	ShowWatchCursor();
	ScanDrives(readSlowDrives);
	InitCursor();
	FindDefault();
	m->selected = -1;
	for (i = 0; i < gPicker.volumeCount; i++)
		if (gPicker.volumes[i].drive == selected && gPicker.volumes[i].enabled)
			m->selected = i;
	if (m->selected < 0 || CountBootableFloppies() > floppies)
		m->selected = FindFirstSelection();
	m->first = FindFirstSelection();
	m->lastRow = -1;
	if (m->autoChoice >= 0 || (gConfig.flags & kCfgAutoChoose))
		m->autoChoice = FindAutoChoice();
	PenPat(&gGray);
	PaintRect(&m->frame);
	PenNormal();
	DrawMenu(m);
}

#endif

/*
 * Run the menu and return the chosen volume, or -1. RunWithQD must be active.
 *
 * Return, Enter or a double-click boots the selection. Esc boots the default,
 * or the initial selection if there is none. Space, or a click in the dot
 * column, makes a volume the default and keeps the menu open. At boot time
 * the menu follows disks that come and go, and Rescan or R reads all drives
 * again.
 *
 * For tests, autoChoice is a volume, else -1. The menu moves its selection
 * there row by row, makes it the default with kCfgSetPRAM, then chooses it.
 */
short RunMenu(short autoChoice)
{
	MenuState		m;
	EventRecord		event;
	long			saveKey1, saveKey2, saveHeapMark;
	short			saveEvtMask, saveEvtQueue;
	Boolean			done, defaultSet;
	short			choice, i;
	unsigned long	lastStep, lastWhen, lastScroll, dblTime;
#if kHasDeferredMenu
	unsigned long	lastWatch;
#endif
	unsigned char	keyChar, keyCode;
	Rect			r;
	Point			where;

	/* The Mac Plus ROM calls these routines to translate keys, but the System
	 * isn't there to provide them. Without them, it only posts the first key.
	 * Later ROMs use _KeyTrans instead.
	 */
	saveKey1 = LMLong(kLMKey1Trans);
	saveKey2 = LMLong(kLMKey2Trans);
	if (saveKey1 == 0)
		LMLong(kLMKey1Trans) = (long)KeyTransStub;
	if (saveKey2 == 0)
		LMLong(kLMKey2Trans) = (long)KeyTransStub;

	/* QuickDraw silently skips text and bitmaps when StackSpace is low.
	 * StackSpace counts from HiHeapMark, which can be just below us on the
	 * Quadra 800 and Power Macs. Lower it to the real end of the heap.
	 */
	saveHeapMark = LMLong(kLMHiHeapMark);
	if (saveHeapMark > LMLong(kLMHeapEnd))
		LMLong(kLMHiHeapMark) = LMLong(kLMHeapEnd);

	OpenPort(&m.port);
	SetPort(&m.port);
	/* Drivers post a disk-inserted event until PostEvent accepts it. The ROM
	 * empties the event queue before it boots, so if we accept the event now,
	 * the System never sees it and doesn't mount the disk. Only accept the
	 * events we use, and restore SysEvtMask at the end.
	 *
	 * We also restore the event queue. On the Quadra AVs and Power Macs, the
	 * ROM's InitEvents does nothing if the queue exists: SysEvtMask would stay
	 * at 0, and the keyboard would be dead.
	 */
	saveEvtMask = LMWord(kLMSysEvtMask);
	saveEvtQueue = LMWord(kLMEventQueue);
	InitEvents(16);
	LMWord(kLMSysEvtMask) = mDownMask | mUpMask | keyDownMask | keyUpMask | autoKeyMask;
	InitFonts();
	InitCursor();
	m.geneva = RealFont(kGeneva, kTextSize);

	m.selected = FindFirstSelection();
	m.first = m.selected;
	DrawMenu(&m);

	dblTime = LMLong(kLMDoubleTime);
	if (dblTime == 0 || dblTime > 120)
		dblTime = kDoubleClick;
	m.lastRow = -1;
	lastWhen = 0;
	m.autoChoice = autoChoice;
	lastStep = TickCount();
#if kHasDeferredMenu
	lastWatch = lastStep;
#endif
	choice = -1;
	done = false;
	defaultSet = false;
	while (!done)
	{
		if (m.autoChoice >= 0 && TickCount() - lastStep >= kAutoStepTicks)
		{
			lastStep = TickCount();
			if (m.selected == m.autoChoice && (gConfig.flags & kCfgSetPRAM)
					&& gPicker.canSetDefault && !defaultSet)
			{
				SetDefault(&m, m.selected);
				defaultSet = true;
			}
			else if (m.selected == m.autoChoice || m.selected < 0)
			{
				choice = m.selected;
				done = true;
			}
			else if (!gPicker.volumes[m.autoChoice].enabled)
				done = true;					/* We can't select this one */
			else
				MoveSelection(&m, FindNextEnabled(m.selected, m.autoChoice > m.selected ? 1 : -1));
			continue;
		}
		if (!GetOSEvent(mDownMask | mUpMask | keyDownMask | keyUpMask | autoKeyMask, &event))
		{
#if kHasDeferredMenu
			if (!InMode(kImmediateMode) && TickCount() - lastWatch >= kWatchTicks)
			{
				if (CheckDrivesChanged())
					Rescan(&m, false);
				lastWatch = TickCount();
			}
#endif
			continue;
		}
		/* Discard these: StillDown returns false if the queue has a mouse event */
		if (event.what == mouseUp || event.what == keyUp)
			continue;
		if (event.what == mouseDown)
		{
			/* A click selects a volume, a double-click boots it */
			for (i = 0; i < gPicker.volumeCount; i++)
			{
				GetRowRect(&m, i, &r);
				if (IsRowVisible(&m, i) && PtInRect(event.where, &r) && gPicker.volumes[i].enabled)
				{
					if (gPicker.canSetDefault && event.where.h < r.left + kDotColumn)
					{
						SetDefault(&m, i);
						break;
					}
					if (i == m.lastRow && event.when - lastWhen <= dblTime)
					{
						choice = i;
						done = true;
					}
					MoveSelection(&m, i);
					m.lastRow = i;
					lastWhen = event.when;
				}
			}
			if (PtInRect(event.where, &m.bootButton) && m.selected >= 0
					&& TrackButton(&m.bootButton))
			{
				choice = m.selected;
				done = true;
			}
			/* Rescan needs event.where, so track the mouse in a copy */
			where = event.where;
			while (PtInRect(where, &m.upArrow) || PtInRect(where, &m.downArrow))
			{
				ScrollBy(&m, PtInRect(where, &m.upArrow) ? -1 : 1);
				lastScroll = TickCount();
				while (StillDown() && TickCount() - lastScroll < kScrollTicks)
					;
				if (!StillDown())
					break;
				GetMouse(&where);
			}
#if kHasDeferredMenu
			if (PtInRect(event.where, &m.rescanButton) && TrackButton(&m.rescanButton))
				Rescan(&m, true);
#endif
			continue;
		}

		keyChar = event.message & charCodeMask;
		keyCode = (event.message & keyCodeMask) >> 8;
		if (keyCode == kKey_Tab)
		{
			/* Tab wraps around at the end of the list */
			i = FindNextEnabled(m.selected, (event.modifiers & shiftKey) ? -1 : 1);
			if (i < 0)
				i = FindNextEnabled((event.modifiers & shiftKey) ? gPicker.volumeCount : -1,
								(event.modifiers & shiftKey) ? -1 : 1);
		}
		else if (keyChar == kChar_Up || keyCode == kKey_Up || keyCode == kKey_PlusUp)
			i = FindNextEnabled(m.selected, -1);
		else if (keyChar == kChar_Down || keyCode == kKey_Down || keyCode == kKey_PlusDown)
			i = FindNextEnabled(m.selected, 1);
		else
		{
			/* Only the arrows and Tab repeat */
			if (event.what == autoKey)
				continue;
			i = m.selected;
			if ((keyChar == kChar_Return || keyChar == kChar_Enter
					|| keyCode == kKey_Return || keyCode == kKey_Enter
					|| keyCode == kKey_PlusEnter) && m.selected >= 0)
			{
				FlashButton(&m.bootButton);
				choice = m.selected;
				done = true;
			}
			else if (keyChar == kChar_Esc || keyCode == kKey_Esc
					|| keyCode == kKey_Delete)
			{
				choice = gPicker.defaultIndex >= 0 ? gPicker.defaultIndex : m.first;
				done = true;
			}
			else if ((keyChar == kChar_Space || keyCode == kKey_Space)
					&& gPicker.canSetDefault && m.selected >= 0)
				SetDefault(&m, m.selected);
#if kHasDeferredMenu
			else if ((keyChar == 'r' || keyChar == 'R' || keyCode == kKey_R) && !InMode(kImmediateMode))
			{
				FlashButton(&m.rescanButton);
				Rescan(&m, true);
				i = m.selected;
			}
#endif
		}
		MoveSelection(&m, i);
	}

	/* Wait until the user releases the button after a double-click: while it's
	 * down, the ROM ejects disks instead of booting them
	 */
	while (Button())
		;

	HideCursor();
	PenPat(&gGray);
	PaintRect(&m.frame);
	PenNormal();
	ClosePort(&m.port);

	LMWord(kLMSysEvtMask) = 0;
	while (GetOSEvent(everyEvent, &event))
		;
	LMWord(kLMSysEvtMask) = saveEvtMask;
	LMWord(kLMEventQueue) = saveEvtQueue;
	LMLong(kLMHiHeapMark) = saveHeapMark;
	LMLong(kLMKey1Trans) = saveKey1;
	LMLong(kLMKey2Trans) = saveKey2;

	return choice;
}

#if kBuildImmediateMode

static void DrawDesktop(long param)
{
	GrafPort	port;
	Rect		r;

	OpenPort(&port);
	SetPort(&port);
	r = port.portRect;
	PaintRect(&r);
	FillRoundRect(&r, 16, 16, &gGray);
	ClosePort(&port);
}

/*
 * Draw the startup desktop as the ROM does. The Mac Plus ROM only draws it
 * after it loads the drivers, so the menu would appear on a black screen.
 */
void PaintDesktop(void)
{
	RunWithQD(DrawDesktop, 0);
}

#endif
