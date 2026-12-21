/***** BEGIN LICENSE BLOCK *****

BSD License

Copyright (c) 2005-2015, NIF File Format Library and Tools
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:
1. Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the distribution.
3. The name of the NIF File Format Library and Tools project may not be
   used to endorse or promote products derived from this software
   without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

***** END LICENCE BLOCK *****/

#include "glview.h"
#include "wwswitch.h"	// the WW_* switch store
#include "features/overlays/debugview.h"	// lane DEBUGVIEW1: the live debug views
#include "filebuf.hpp"	// MODULES1: FileBuffer::trimMappedViews
#include "ui/widgets/wwnumberfield.h"	// Wave 178: the screenshot dialog's JPEG Quality field
#include "wwhwuse.h"	// lane EMPTY240 round 3: the stream pool, the RAM cache and the archive census in `hardware use:`
#include "features/vkframe/vkframe.h"	// lane VKFRAME1: the Vulkan frame's words in `hardware use:`, the `vk frame:` line
#include "features/vkframe/vkpresent.h"	// lane VKFRAME1 PRESENT FIRST: the frame to the screen through a Vulkan swapchain
#include "features/vkframe/vkedovl.h"	// Wave 150B.2: pure-Vulkan 3D editor overlays
#include "features/vkframe/vkpick.h"	// Wave 150B.2: pure-Vulkan R32_UINT picking
#include "features/vkframe/vkobjmesh.h"	// Wave 150C: pure-Vulkan direct mesh/scene renderer
#include "features/vkframe/vkdirect_scene.h"	// Wave 150C.2: pure-Vulkan direct Single-NIF / .BTO scene bridge
#include "features/vkframe/vkcell_scene.h"	// Wave 150D.2: pure-Vulkan Cell View scene, G-buffer & near geometry bridge
#include "features/near/cellbindless.h"	// lane EMPTY240 R3-4: the `near draws:` line's bindless and multi-draw verdict
#include "features/ao/ao.h"	// lane EMPTY240 R3-4: and the depth prepass's note
#include "features/ao/cellaomethod.h"
#include "features/air/cellvolair.h"
#include "features/clouds/cloudvol.h"
#include "features/clouds/cloudmap.h"
#include "features/clouds/cloudshadow.h"
#include "features/exposure/physunits.h"
#include "features/gi/cellssgi.h"
#include "features/post/cellbloom.h"
#include "features/sky/atmosphere.h"
#include "features/weather/esmweather.h"
#include "gl/scenelighting.h"
#include "wwflyfix.h"	// FLYFIX1's free-camera rules (their old way is a test twin now)
#include "cellspeed.h"
#include "cellcambounds.h"	// the camera never shows an out-of-bounds or under-terrain view
#include "cellstream.h"		// the cells round the camera
#include "celltexahead.h"
#include "cellstreamtex.h"	// lane STREAMTEX1: the stream texture pool

#include "rdccapture.h"

#include "message.h"
#include "nifskope.h"
#include "cellclick.h"		// one call, in mouseReleaseEvent
#include "gl/controllers.h"
#include "gl/lookdevstage.h"
#include "features/shadows/sunshadow.h"
#include "features/shadows/shadowset.h"	// contact shadows
#include "features/near/cellcull.h"
#include "features/particles/glparticles.h"
#include "gl/renderer.h"
#include "features/exposure/cellhdr.h"
#include "features/post/celllensflare.h"	// lane LIGHTS3 (LENSFLARE1)
#include "features/weather/cellprecip.h"	// lane WEATHERLOOK1 B
#include "features/post/gametaa.h"	// lane MOTION1: the game's temporal AA
#include "features/post/taainputs.h"	// lane TAAINPUTS1: velocity + reactive mask for a temporal resolve
#include "features/post/cellpost.h"	// lane GRASSMB1: the game's depth of field + motion blur
#include "gl/cellgrass.h"	// lane GRASSMB1: the grass wind's clock
#include "features/far-lod/impostorchunk.h"
#include "features/far-lod/cellfarlod.h"		// the far field's planes, sway and cards
#include "features/far-lod/lodpreview.h"		// Wave 151B: FarLOD ring-hide filter for Pure-Vulkan pick
#include "features/water/cellwater.h"	// far water held until its dry mask's lookup lands
#include "features/water/endlesssea.h"	// lane FARSEA1: the endless sea follows the camera; the far plane reaches its rim
#include "features/far-ground/landlodspec.h"		// the land-LOD blend centre's glide
#include "cellmodpick.h"	// "Mods differ from the far LOD bake" over the view
#include "features/far-lod/impostorpreviewtest.h"
#include "gl/glshape.h"
#include "gl/gltex.h"
#include "model/nifmodel.h"
#include "model/undocommands.h"
#include "data/nifitem.h"
#include "nifsnapshot.h"
#include "features/gi/probesky.h"	// one call a frame
#include "features/air/cellairzone.h"	// the hand-placed volumes' overlay
#include "celledit.h"	// the cell view's place mode
#include "cellsurface.h"	// the surface pick's planes
#include "features/gi/rtddgicell.h"	// the ray-traced GI volume, one call a frame
#include "celldoorlive.h"	// one call a frame
#include "cellworldanim.h"	// the cell's world clock
#include "gl/wwuploadcap.h"	// lane EMPTY240 R4-1: the paint's upload budget
#include "wwsyncwait.h"	// lane EMPTY240 R4-2: the `frame overlap:` line
#include "wwbetweenpaints.h"	// lane EMPTY240 R5-3: the `between paints:` line
#include "shortcutregistry.h"
#include "wwskin.h"
#include "features/near/cellqueue.h"
#include "spells/animationsetup.h"
#include "skeletontools.h"	// skeletonAnalyse: the Skeleton Manager's own classes
#include "ui/settingsdialog.h"
#include "ui/widgets/fileselect.h"
#include "fp32vec4.hpp"
#include "ui/widgets/filebrowser.h"
#include "qt5compat.hpp"
#include "spells/blocks.h"	// blockLink for Separate / Duplicate
#include "spells/simplify.h"	// tlSimplifyShapeToRatio for the Decimate operator

#include <atomic>
#include <memory>
#include <thread>

#include <QApplication>
#include <QFontMetrics>
#include <QActionGroup>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QCursor>
#include <QDebug>
#include <QHash>
#include <QSet>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QGroupBox>
#include <QImageWriter>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QInputDialog>
#include <QMouseEvent>
#include <QScreen>
#include <QTimer>
#include <QElapsedTimer>
#include <QThreadPool>	// lane EMPTY240 LATE ITEM 5: the workers in the `hardware use:` line

namespace {
static float g_wwVkSplitX = -1.0f;
static int g_wwVkFlatChannel = 0;
static inline void wwVkSetFlatSplit( float splitX, int flatChannel )
{
	g_wwVkSplitX = splitX;
	g_wwVkFlatChannel = flatChannel;
}

//! A QMenu that cancels itself once the pointer moves well clear of it, so the small operator pop-ups (Delete /
//! Merge / Separate / Snap / Set Origin) close on hover-out, Blender-style.
class AutoCloseMenu final : public QMenu
{
public:
	explicit AutoCloseMenu( QWidget * parent = nullptr ) : QMenu( parent )
	{
		m_timer.setInterval( 60 );
		connect( &m_timer, &QTimer::timeout, this, [this]() {
			if ( !geometry().adjusted( -46, -46, 46, 46 ).contains( QCursor::pos() ) )
				close();
		} );
	}
protected:
	void showEvent( QShowEvent * e ) override { QMenu::showEvent( e ); m_timer.start(); }
	void hideEvent( QHideEvent * e ) override { m_timer.stop(); QMenu::hideEvent( e ); }
private:
	QTimer m_timer;
};
}
#include <QMimeData>
#include <QMouseEvent>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QPainter>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QSpinBox>
#include <QSurface>
#include <QTimer>
#include <QToolBar>
#include <QWindow>

#include <QBuffer>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QOpenGLFramebufferObject>
#include <QOpenGLExtraFunctions>	// the GPU timer
#include "gl/celllights.h"	// the imagespace measure
#include "features/sky/atmosphere.h"	// the sky in the exposure's mean
#include "features/gi/cellprobeview.h"	// the Pass overlays
#include "features/gi/cellvolumeview.h"	// the Space stage's view
#include "features/reflections/cellssr.h"
#include "features/gi/cellssgi.h"
#include "features/air/cellvolair.h"
#include "features/reflections/cellreflprobe.h"
#include "features/shared/cellpasstime.h"
#include "gl/geokeepclock.h"
#include "features/far-ground/cellfarground.h"
#include "features/water/cellocean.h"
#include "features/water/cellunderwater.h"
#include "features/clouds/cloudvol.h"	// the volume clouds' depth test
#include "features/exposure/physunits.h"	// lane PHYSUNITS1: emissives in cd/m2
#include "wwloadwatch.h"	// lane PERFLOAD1 P5: the frame's unbracketed steps name themselves to the main-thread watch
#include "framepacer.h"	// lane EMPTY240 ITEM 0: the next frame starts when the last one is done
#include "harnesswindow.h"	// wwWorldClockLive: a harness keeps the old pacing

// NOTE: The FPS define is a frame limiter,
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#ifdef near
#undef near
#endif
#ifdef far
#undef far
#endif
#ifdef ERROR
#undef ERROR
#endif
#endif
//	NOT the guaranteed FPS in the viewport.
//	Also the QTimer is integer milliseconds
//	so 60 will give you 1000/60 = 16, not 16.666
//	therefore it's really 62.5FPS
#define FPS 144

#define ZOOM_MIN 1.0
#define ZOOM_MAX 1000.0

#define DEBUG_FRAME_TIME 0

//! @file glview.cpp GLView implementation


//! Blender's default user perspective, in this program's Euler convention.
static const Vector3 wwBlenderStartupRotation = { -63.5593f, 0.0f, 133.3081f };

//! WW_CAMERA_LOG=<file>: append every camera reorientation and who asked.
static void wwCameraLog( const char * where, const Vector3 & rot, int state )
{
	WW_SWITCH_STATIC( QString, path, wwEnvStr( "WW_CAMERA_LOG" ) );
	if ( path.isEmpty() )
		return;
	QFile f( path );
	if ( !f.open( QIODevice::Append | QIODevice::Text ) )
		return;
	QTextStream ts( &f );
	ts << where << "  Rot=" << rot[0] << ", " << rot[1] << ", " << rot[2]
	   << "  view=" << state << "\n";
}

const Vector3 GLView::viewRotations[6] = {
	{ 0.0f, 0.0f, 0.0f },		// Top
	{ 180.0f, 0.0f, 0.0f },		// Bottom
	{ -90.0f, 0.0f, -90.0f },	// Left
	{ -90.0f, 0.0f, 90.0f },	// Right
	{ -90.0f, 0.0f, 180.0f },	// Front
	{ -90.0f, 0.0f, 0.0f }		// Back
};

//! Register the 3D viewport's rebindable shortcuts (once per process). Every id here has at least one matches()
//! call in GLView::keyPressEvent or NifSkope::eventFilter; the settings Shortcuts page edits them.
static void tlRegisterViewportShortcuts()
{
	static bool done = false;
	if ( done )
		return;
	done = true;
	auto & r = ShortcutRegistry::get();
	const QString cat = QObject::tr( "3D Viewport" );
	const QString catSel = QObject::tr( "3D Viewport - Selection" );
	const QString catEdit = QObject::tr( "3D Viewport - Edit Mode" );
	const QString catObj = QObject::tr( "3D Viewport - Object Mode" );

	r.reg( "viewport.toggle_edit_mode", QObject::tr( "Toggle Object / Edit Mode" ), cat, QKeySequence( Qt::Key_Tab ) );
	r.reg( "viewport.quick_menu", QObject::tr( "Specials Quick Menu" ), cat, QKeySequence( Qt::Key_W ) );
	r.reg( "viewport.transform.move", QObject::tr( "Move (modal transform)" ), cat, QKeySequence( Qt::Key_G ) );
	r.reg( "viewport.transform.rotate", QObject::tr( "Rotate (modal transform)" ), cat, QKeySequence( Qt::Key_R ) );
	r.reg( "viewport.transform.scale", QObject::tr( "Scale (modal transform)" ), cat, QKeySequence( Qt::Key_S ) );
	r.reg( "viewport.hide", QObject::tr( "Hide Selection" ), cat, QKeySequence( Qt::Key_H ) );
	r.reg( "viewport.unhide_all", QObject::tr( "Unhide All" ), cat, QKeySequence( Qt::ALT | Qt::Key_H ) );
	r.reg( "viewport.duplicate", QObject::tr( "Duplicate" ), cat, QKeySequence( Qt::SHIFT | Qt::Key_D ) );
	r.reg( "viewport.snap", QObject::tr( "Snap Menu" ), cat, QKeySequence( Qt::SHIFT | Qt::Key_S ) );
	r.reg( "viewport.frame_selection", QObject::tr( "Frame Selection" ), cat, QKeySequence( Qt::Key_Period ) );
	r.reg( "viewport.free_camera", QObject::tr( "Free Camera (Fly / Walk)" ), cat, QKeySequence( Qt::SHIFT | Qt::Key_F ) );
	r.reg( "viewport.snap_cursor_median", QObject::tr( "Snap 3D Cursor to Selection" ), cat, QKeySequence( Qt::SHIFT | Qt::Key_C ) );

	/* Navigation. The last hard-coded keys in the viewport, and the two most
	 * worth being able to change: rotating and zooming are what someone arriving
	 * from another program reaches for first, and they were the only viewport
	 * keys the shortcuts page could not offer.
	 */
	const QString catNav = QObject::tr( "3D Viewport - Navigation" );
	r.reg( "viewport.nav.rotate_up", QObject::tr( "Rotate View Up" ), catNav, QKeySequence( Qt::Key_Up ) );
	r.reg( "viewport.nav.rotate_down", QObject::tr( "Rotate View Down" ), catNav, QKeySequence( Qt::Key_Down ) );
	r.reg( "viewport.nav.rotate_left", QObject::tr( "Rotate View Left" ), catNav, QKeySequence( Qt::Key_Left ) );
	r.reg( "viewport.nav.rotate_right", QObject::tr( "Rotate View Right" ), catNav, QKeySequence( Qt::Key_Right ) );
	r.reg( "viewport.nav.zoom_in", QObject::tr( "Zoom In" ), catNav, QKeySequence( Qt::Key_PageUp ) );
	r.reg( "viewport.nav.zoom_out", QObject::tr( "Zoom Out" ), catNav, QKeySequence( Qt::Key_PageDown ) );
	// only live in free camera / walk mode, where the letters are not transforms
	const QString catFly = QObject::tr( "3D Viewport - Fly / Walk" );
	r.reg( "viewport.nav.move_forward", QObject::tr( "Move Forward" ), catFly, QKeySequence( Qt::Key_W ) );
	r.reg( "viewport.nav.move_back", QObject::tr( "Move Back" ), catFly, QKeySequence( Qt::Key_S ) );
	r.reg( "viewport.nav.move_left", QObject::tr( "Move Left" ), catFly, QKeySequence( Qt::Key_A ) );
	r.reg( "viewport.nav.move_right", QObject::tr( "Move Right" ), catFly, QKeySequence( Qt::Key_D ) );
	r.reg( "viewport.nav.move_up", QObject::tr( "Move Up" ), catFly, QKeySequence( Qt::Key_E ) );
	r.reg( "viewport.nav.move_down", QObject::tr( "Move Down" ), catFly, QKeySequence( Qt::Key_Q ) );

	r.reg( "viewport.select.all", QObject::tr( "Select All (toggle)" ), catSel, QKeySequence( Qt::Key_A ) );
	r.reg( "viewport.select.none", QObject::tr( "Deselect All" ), catSel, QKeySequence( Qt::ALT | Qt::Key_A ) );
	r.reg( "viewport.select.invert", QObject::tr( "Invert Selection" ), catSel, QKeySequence( Qt::CTRL | Qt::Key_I ) );
	r.reg( "viewport.select.box", QObject::tr( "Box Select" ), catSel, QKeySequence( Qt::Key_B ) );
	r.reg( "viewport.select.circle", QObject::tr( "Circle Select" ), catSel, QKeySequence( Qt::Key_C ) );
	r.reg( "viewport.select.more", QObject::tr( "Select More" ), catSel, QKeySequence( Qt::CTRL | Qt::Key_Equal ) );
	r.reg( "viewport.select.less", QObject::tr( "Select Less" ), catSel, QKeySequence( Qt::CTRL | Qt::Key_Minus ) );
	r.reg( "viewport.select.linked", QObject::tr( "Select Linked" ), catSel, QKeySequence( Qt::CTRL | Qt::Key_L ) );
	r.reg( "viewport.select.linked_angle", QObject::tr( "Select Linked by Angle" ), catSel,
		QKeySequence( Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_F ) );
	r.reg( "viewport.select.checker", QObject::tr( "Checker Deselect" ), catSel, QKeySequence() );
	r.reg( "viewport.proportional", QObject::tr( "Proportional Editing (toggle)" ), catEdit, QKeySequence( Qt::Key_O ) );
	r.reg( "viewport.proportional_falloff", QObject::tr( "Cycle Proportional Falloff" ), catEdit, QKeySequence( Qt::SHIFT | Qt::Key_O ) );

	r.reg( "viewport.pick_vertex", QObject::tr( "Pick Mode: Vertex (Shift extends)" ), catEdit, QKeySequence( Qt::Key_1 ) );
	r.reg( "viewport.pick_edge", QObject::tr( "Pick Mode: Edge (Shift extends)" ), catEdit, QKeySequence( Qt::Key_2 ) );
	r.reg( "viewport.pick_face", QObject::tr( "Pick Mode: Face (Shift extends)" ), catEdit, QKeySequence( Qt::Key_3 ) );
	r.reg( "viewport.extrude", QObject::tr( "Extrude Region" ), catEdit, QKeySequence( Qt::Key_E ) );
	r.reg( "viewport.inset", QObject::tr( "Inset Faces" ), catEdit, QKeySequence( Qt::Key_I ) );
	r.reg( "viewport.fill", QObject::tr( "Make Face (quad) / Fill / Bridge" ), catEdit, QKeySequence( Qt::Key_F ) );
	r.reg( "viewport.tris_to_quads", QObject::tr( "Tris to Quads" ), catEdit, QKeySequence( Qt::ALT | Qt::Key_J ) );
	r.reg( "viewport.triangulate", QObject::tr( "Triangulate Faces" ), catEdit, QKeySequence( Qt::CTRL | Qt::Key_T ) );
	r.reg( "viewport.loop_cut", QObject::tr( "Loop Cut" ), catEdit, QKeySequence( Qt::CTRL | Qt::Key_R ) );
	r.reg( "viewport.knife", QObject::tr( "Knife" ), catEdit, QKeySequence( Qt::Key_K ) );
	r.reg( "viewport.edge_slide", QObject::tr( "Edge Slide" ), catEdit, QKeySequence( Qt::SHIFT | Qt::Key_V ) );
	r.reg( "viewport.dissolve", QObject::tr( "Dissolve Vertices" ), catEdit, QKeySequence( Qt::CTRL | Qt::Key_X ) );
	r.reg( "viewport.split", QObject::tr( "Split" ), catEdit, QKeySequence( Qt::Key_Y ) );
	r.reg( "viewport.rip", QObject::tr( "Rip" ), catEdit, QKeySequence( Qt::Key_V ) );
	r.reg( "viewport.bevel", QObject::tr( "Bevel" ), catEdit, QKeySequence( Qt::CTRL | Qt::Key_B ) );
	r.reg( "viewport.normals_recalc_outside", QObject::tr( "Recalculate Normals Outside" ), catEdit,
		QKeySequence( Qt::CTRL | Qt::Key_N ) );
	r.reg( "viewport.normals_recalc_inside", QObject::tr( "Recalculate Normals Inside" ), catEdit,
		QKeySequence( Qt::CTRL | Qt::SHIFT | Qt::Key_N ) );
	r.reg( "viewport.normals_menu", QObject::tr( "Normals Menu" ), catEdit,
		QKeySequence( Qt::ALT | Qt::Key_N ) );
	r.reg( "viewport.merge", QObject::tr( "Merge Menu" ), catEdit, QKeySequence( Qt::Key_M ) );
	r.reg( "viewport.separate", QObject::tr( "Separate Menu" ), catEdit, QKeySequence( Qt::Key_P ) );
	r.reg( "viewport.delete", QObject::tr( "Delete Menu" ), catEdit, QKeySequence( Qt::Key_X ) );
	// Blender's other delete key: no menu in edit mode, no confirmation in object mode.
	r.reg( "viewport.delete_now", QObject::tr( "Delete Without Asking" ), catEdit,
		QKeySequence( Qt::Key_Delete ) );
	r.reg( "viewport.repeat_last", QObject::tr( "Repeat Last Operator" ), catEdit,
		QKeySequence( Qt::SHIFT | Qt::Key_R ) );
	r.reg( "viewport.panel_to_cursor", QObject::tr( "Adjust Panel at Cursor" ), catEdit,
		QKeySequence( Qt::Key_F9 ) );

	r.reg( "viewport.add_primitive", QObject::tr( "Add Primitive Menu" ), catObj, QKeySequence( Qt::SHIFT | Qt::Key_A ) );
	r.reg( "viewport.join", QObject::tr( "Join Selected Objects" ), catObj, QKeySequence( Qt::CTRL | Qt::Key_J ) );
	r.reg( "viewport.decimate", QObject::tr( "Decimate Selected Objects" ), catObj,
		QKeySequence( Qt::CTRL | Qt::SHIFT | Qt::Key_D ) );
	r.reg( "viewport.parent_set", QObject::tr( "Set Parent Menu" ), catObj, QKeySequence( Qt::CTRL | Qt::Key_P ) );
	r.reg( "viewport.parent_clear", QObject::tr( "Clear Parent Menu" ), catObj, QKeySequence( Qt::ALT | Qt::Key_P ) );

	r.reg( "viewport.paint_fill", QObject::tr( "Paint: Fill Selection (weight / segment)" ), cat,
		QKeySequence( Qt::CTRL | Qt::Key_X ) );
	// unbound by default; the Shortcuts page also offers this as a combo box
	r.reg( "viewport.swap_mouse_select", QObject::tr( "Swap Select / Place-Gizmo Mouse Buttons" ), cat,
		QKeySequence() );
}

void wwStartupMark( const char * stage );	// main.cpp (lane STARTSPEED1)

GLView::GLView( QWindow * p )
	: QWindow( p )
{
	// Wave 150D.4: default-ON Pure-Vulkan 1.2 EVERYWHERE (Single-NIF, .BTO, AND Cell View — zero QOpenGLContext, zero GLSL compile).
	// Opt-out strictly via WW_VK_PURE=0 or WW_VKVIEW=0/red for A/B diagnostic baselines only.
	const bool pureBlocked = ( wwEnv( "WW_VK_PURE" ).trimmed() == "0"
		|| wwEnv( "WW_VKVIEW" ).trimmed() == "0"
		|| wwEnvInt( "WW_VKVIEW_RED" ) == 1
		|| wwEnvInt( "WW_VKPRESENT_RED" ) == 1 );
	vkPureMode = !pureBlocked;
	// Keep OpenGLSurface capability on the native HWND (creates NO QOpenGLContext unless ensureGlInitialized() is called)
	// so opening a Cell View dynamically inside a Pure-Vulkan window transitions seamlessly without recreating the HWND.
	setSurfaceType( wwEnvInt( "WW_VK_PURE" ) == 1 ? QSurface::VulkanSurface : QSurface::OpenGLSurface );
	tlRegisterViewportShortcuts();
	wwStartupMark( "gl view: window + shortcuts" );	// lane STARTSPEED1: the GL view's sub-stages
	QSettings settings;
	int	aa = settings.value( "Settings/Render/General/Msaa Samples", 2 ).toInt();
	editDeformedCage = settings.value( "GLView/Edit/DeformedCage", true ).toBool();
	selectWithRightMouse = settings.value( "Shortcuts/MouseSelect" ).toString() == QLatin1String( "right" );
	mirrorEditing = settings.value( "GLView/Edit/MirrorX", false ).toBool();
	aa = std::clamp< int >( aa, 0, 4 );

	QSurfaceFormat	fmt;

	// OpenGL version (4.1 or 4.2, core profile)
	fmt.setRenderableType( QSurfaceFormat::OpenGL );
	fmt.setMajorVersion( 4 );
#ifdef Q_OS_MACOS
	fmt.setMinorVersion( 1 );
#else
	fmt.setMinorVersion( 2 );
#endif
	fmt.setProfile( QSurfaceFormat::CoreProfile );
	fmt.setOption( QSurfaceFormat::DeprecatedFunctions, false );

	// V-Sync: off unless the View > Vertical Sync row (or WW_VSYNC=1, or the red WW_FRAMETIMER_RED=1) asks (EMPTY240)
	fmt.setSwapInterval( ( DEBUG_FRAME_TIME || !wwVsyncOn() ) ? 0 : 1 );
	fmt.setSwapBehavior( QSurfaceFormat::DoubleBuffer );

	fmt.setDepthBufferSize( 24 );
	fmt.setStencilBufferSize( 8 );
	int msaa = 1 << aa;
	// WW_MSAA=<1|2|4|8|16> overrides the saved MSAA (1 = off); WW_MSAA_RED=1 ignores it
	if ( !qEnvironmentVariableIsEmpty( "WW_MSAA" ) && qEnvironmentVariableIntValue( "WW_MSAA_RED" ) == 0 ) {
		const int want = qEnvironmentVariableIntValue( "WW_MSAA" );
		if ( want == 0 || want == 1 || want == 2 || want == 4 || want == 8 || want == 16 )
			msaa = std::max( want, 1 );
		qInfo().noquote() << QStringLiteral( "cell aa: view MSAA %1 (WW_MSAA=%2; saved setting %3)" ).arg( msaa ).arg( want ).arg( 1 << aa );
	} else if ( !qEnvironmentVariableIsEmpty( "WW_MSAA" ) ) {
		qInfo().noquote() << QStringLiteral( "cell aa: view MSAA %1 (WW_MSAA ignored: WW_MSAA_RED=1)" ).arg( msaa );
	}
	fmt.setSamples( msaa );

	if ( !vkPureMode )
		GpuDriven::requestContext( fmt );	// lane GPUDRIVEN1: 4.6 core when the driver makes one (WW_GPUDRIVEN=0: 4.2)
	wwStartupMark( "gl view: context probe" );

	setFormat( fmt );

	view = ViewDefault;
	debugMode = DbgNone;
	perspectiveMode = true;
	animState = AnimEnabled;

	Zoom = 1.0;

	doCenter  = false;
	doCompile = 0;

	model = nullptr;

	time = 0.0f;
	Dist = 128.0f;
	lastTime = std::chrono::steady_clock::now();

	textures = new TexCache( this );
	wwStartupMark( "gl view: texture cache" );

	updateSettings();
	wwStartupMark( "gl view: settings" );
	view = cfg.startupDirection;
	if ( int i = int( view ) - int( ViewTop ); i >= 0 && i <= 5 )
		Rot = viewRotations[i];
	else if ( view == ViewUser )
		Rot = wwBlenderStartupRotation;
	wwCameraLog( "ctor", Rot, int( view ) );

	scene = new Scene( textures );
	wwStartupMark( "gl view: scene" );
	connect( textures, &TexCache::sigRefresh, this, static_cast<void (GLView::*)()>(&GLView::update) );
	connect( scene, &Scene::sceneUpdated, this, static_cast<void (GLView::*)()>(&GLView::update) );

	timer = new QTimer( this );
	timer->setInterval( 1000 / FPS );
	timer->start();
	connect( timer, &QTimer::timeout, this, &GLView::advanceGears );

	lightVisTimeout = 1500;
	lightVisTimer = new QTimer( this );
	lightVisTimer->setSingleShot( true );
	connect( lightVisTimer, &QTimer::timeout, [this]() { setVisMode( Scene::VisLightPos, false ); update(); } );

	connect( NifSkope::getOptions(), &SettingsDialog::flush3D, textures, &TexCache::flush );
	connect( NifSkope::getOptions(), &SettingsDialog::update3D, this, &GLView::update3D );

	setMinimumSize( QSize( 50, 50 ) );
	wwStartupMark( "gl view: timers" );
}

GLView::~GLView()
{
	updateFlyRawInput( false );
	wwVkDirectSceneClearCache();
	if ( glCtx && glCtx->isValid() ) {
		auto	prvContext = pushGLContext();

		flush();
		delete textures;
		delete scene;

		popGLContext( prvContext );
		glCtx->doneCurrent();
	} else {
		delete textures;
		delete scene;
	}
	delete glCtx;
	glCtx = nullptr;
}

bool GLView::ensureGlInitialized()
{
	if ( vkPureMode )
		return false;
	if ( !glCtx ) {
		glCtx = new QOpenGLContext( this );
		glCtx->setFormat( requestedFormat() );
		if ( !glCtx->create() ) {
			delete glCtx;
			glCtx = nullptr;
			return false;
		}
	}
	if ( !glInited ) {
		if ( !handle() )
			create();
		if ( !glCtx->makeCurrent( this ) )
			return false;
		glInited = true;
		initializeGL();
		const double p = devicePixelRatioF();
		const int pw = std::max( int( p * width() + 0.5 ), 1 );
		const int ph = std::max( int( p * height() + 0.5 ), 1 );
		resizeGL( pw, ph );
	}
	return true;
}

void GLView::makeCurrent()
{
	if ( vkPureMode )
		return;
	if ( !glCtx ) {
		glCtx = new QOpenGLContext( this );
		glCtx->setFormat( requestedFormat() );
		if ( !glCtx->create() ) {
			delete glCtx;
			glCtx = nullptr;
			return;
		}
	}
	if ( !handle() )
		create();
	if ( glCtx && glCtx->isValid() )
		glCtx->makeCurrent( this );
}

void GLView::doneCurrent()
{
	if ( glCtx )
		glCtx->doneCurrent();
}

void GLView::paintFallback()
{
	if ( !isExposed() || !ensureGlInitialized() || !glCtx || !glCtx->isValid() )
		return;
	if ( !glCtx->makeCurrent( this ) )
		return;
	paintGL();
	glCtx->swapBuffers( this );
	emit frameSwapped();
}

void GLView::paintFrameNow()
{
	if ( !isExposed() || width() < 1 || height() < 1 )
		return;
	if ( vkPureMode ) {
		// Wave 150D.4: pure-Vulkan zero-GL path for both Single-NIF and Cell View (no QOpenGLContext created)
		if ( WwVkPresent::frame( this, [this]() { paintGL(); }, nullptr ) )
			emit frameSwapped();
		return;
	}
	if ( !ensureGlInitialized() )
		return;
	if ( WwVkPresent::frame( this, [this]() { paintGL(); }, glCtx ) ) {
		emit frameSwapped();
		return;
	}
	paintFallback();
}

void GLView::exposeEvent( QExposeEvent * e )
{
	QWindow::exposeEvent( e );
	if ( isExposed() )
		paintFrameNow();
}

QWidget * GLView::createWindowContainer( QWidget * parent )
{
	graphicsView = QWidget::createWindowContainer( this, parent );
	graphicsView->setContextMenuPolicy( Qt::PreventContextMenu );
	graphicsView->setFocusPolicy( Qt::ClickFocus );
	graphicsView->setAcceptDrops( true );
	graphicsView->setMinimumSize( QSize( 50, 50 ) );

	graphicsView->installEventFilter( parent );
	installEventFilter( graphicsView );

	return graphicsView;
}

//! Enter or leave Physics Sim mode:
//! The simulated pose is pushed through setCollisionPreview, the same channel the collision tools already draw
//! through, so nothing in the render path had to learn about ragdolls.
bool GLView::setPhysicsSimMode( bool on, int systemBlock )
{
	if ( !on ) {
		const bool was = physicsPreview.active();
		physicsPreview.stop();
		clearCollisionPreview();
		update();
		if ( was ) {
			// the scene gets its ruler back
			refreshPhysicsTimeline();
			emit physicsSimModeChanged( false );
		}
		return false;
	}
	/* A request for a PARTICULAR system restarts even if one is already running.
	 * A skeleton file holds several, and picking a different one is a change of
	 * subject, not a no-op.
	 */
	if ( physicsPreview.active() ) {
		if ( systemBlock < 0 || systemBlock == physicsPreview.systemBlock() )
			return true;
		physicsPreview.stop();
	}

	QString error;
	if ( !physicsPreview.start( model, &error, systemBlock ) ) {
		physicsPreview.stop();
		return false;
	}
	setCollisionPreview( physicsPreview.soup() );
	update();
	refreshPhysicsTimeline();
	emit physicsSimModeChanged( true );
	return true;
}

void GLView::physicsTick( float dt )
{
	if ( !physicsPreview.active() )
		return;
	const int before = physicsPreview.frameCount();
	physicsPreview.step( dt );
	// pushed every tick even while paused: a paused sim still moves when it is
	// being dragged, and a preview that only refreshed while running would show
	// the grab doing nothing
	setCollisionPreview( physicsPreview.soup() );
	// the timeline's ruler is the recording's length, so it has to hear about
	// every frame added -- and about the oldest being dropped at the cap
	if ( physicsPreview.frameCount() != before )
		refreshPhysicsTimeline();
}

bool GLView::physicsMousePress( QMouseEvent * event )
{
	if ( !physicsPreview.active() )
		return false;
	Vector3 ro, rd;
	if ( event->button() == cursorPlaceButton() ) {
		// In this mode the secondary button does ONE thing: pin:
		// Consumed whether or not it hits, because everything else that button normally does fights with
		// pinning -- a right-drag zooms the camera, and a right-click release drops the 3D cursor, so a
		// successful pin also moved the cursor and a missed one moved the cursor AND the camera.
		mouseRayWorld( event->position(), ro, rd );
		physicsPreview.togglePin( ro, rd );
		return true;
	}
	if ( event->button() != selectMouseButton() )
		return false;
	mouseRayWorld( event->position(), ro, rd );
	// a miss is not consumed, so clicking empty space still orbits the camera
	return physicsPreview.press( ro, rd );
}

bool GLView::physicsMouseMove( QMouseEvent * event )
{
	if ( !physicsPreview.active() )
		return false;
	// a held secondary button must not zoom: see physicsMousePress
	if ( event->buttons() & cursorPlaceButton() )
		return true;

	// Ctrl turns what the hand is holding instead of moving it:
	// The physics gun's other gesture, and it needs a modifier rather than a mode because the two are used
	// together -- you drag a limb roughly into place, turn it, and nudge it again, all inside one grab.
	if ( physicsPreview.grabbing() && ( event->modifiers() & Qt::ControlModifier ) ) {
		const QPointF d = event->position() - physicsRotateLast;
		physicsRotateLast = event->position();
		if ( !physicsPreview.grabRotating() ) {
			// the camera's axes in world space, captured once for the whole gesture
			// the same inverse the picking ray is built with, so "right" here and
			// right on screen are the same direction
			const Matrix inv = viewTransform().rotation.inverted();
			physicsPreview.beginGrabRotate( inv * Vector3( 1, 0, 0 ),
				inv * Vector3( 0, 1, 0 ), inv * Vector3( 0, 0, -1 ) );
			return true;      // the first move only establishes the frame
		}
		// a quarter turn across the width of the viewport, which is a comfortable
		// rate: fine enough to place a hand, fast enough to flip a torso
		const float perPixel = 1.5708f / float( std::max( 200, width() ) );
		physicsPreview.addGrabRotate( float( d.x() ) * perPixel, float( d.y() ) * perPixel,
			0.0f, ( event->modifiers() & Qt::ShiftModifier ) != 0 );
		return true;
	}
	physicsRotateLast = event->position();

	Vector3 ro, rd;
	mouseRayWorld( event->position(), ro, rd );
	return physicsPreview.move( ro, rd );
}

//! The wheel reels the held body in and out, and rolls it with Ctrl.
bool GLView::physicsWheel( QWheelEvent * event )
{
	if ( !physicsPreview.active() || !physicsPreview.grabbing() )
		return false;
	const float notches = float( event->angleDelta().y() ) / 120.0f;
	if ( !( std::fabs( notches ) > 1.0e-6f ) )
		return false;

	if ( event->modifiers() & Qt::ControlModifier ) {
		if ( !physicsPreview.grabRotating() ) {
			// the same inverse the picking ray is built with, so "right" here and
			// right on screen are the same direction
			const Matrix inv = viewTransform().rotation.inverted();
			physicsPreview.beginGrabRotate( inv * Vector3( 1, 0, 0 ),
				inv * Vector3( 0, 1, 0 ), inv * Vector3( 0, 0, -1 ) );
		}
		// a notch is 15 degrees, which is the snap increment, so rolling with Shift
		// held steps cleanly from one detent to the next
		physicsPreview.addGrabRotate( 0.0f, 0.0f, notches * PhysicsPreview::ROTATE_SNAP,
			( event->modifiers() & Qt::ShiftModifier ) != 0 );
		emit gizmoStatus( tr( "Roll" ) );
		return true;
	}

	physicsPreview.adjustGrabDepth( notches, ( event->modifiers() & Qt::ShiftModifier ) != 0 );
	emit gizmoStatus( tr( "Hand at %1" ).arg( double( physicsPreview.grabDepth() ), 0, 'f', 1 ) );
	return true;
}

bool GLView::physicsMouseRelease( QMouseEvent * event )
{
	if ( !physicsPreview.active() )
		return false;
	// swallow the secondary release so it cannot place the 3D cursor
	if ( event->button() == cursorPlaceButton() )
		return true;
	return physicsPreview.release();
}

bool GLView::physicsKeyPress( QKeyEvent * event )
{
	if ( !physicsPreview.active() )
		return false;
	/* 1..6 pick a tool, the way a paint program numbers its brushes, and the
	 * rest are the playback controls. Deliberately no modifiers: in this mode the
	 * hands are on the mouse and these have to be reachable one-handed.
	 */
	switch ( event->key() ) {
	case Qt::Key_1: physicsPreview.setTool( PhysicsPreview::Tool::Grab );  return true;
	case Qt::Key_2: physicsPreview.setTool( PhysicsPreview::Tool::Shoot ); return true;
	case Qt::Key_3: physicsPreview.setTool( PhysicsPreview::Tool::Blast ); return true;
	case Qt::Key_4: physicsPreview.setTool( PhysicsPreview::Tool::Wind );  return true;
	case Qt::Key_5: physicsPreview.setTool( PhysicsPreview::Tool::Punt );  return true;
	case Qt::Key_6: physicsPreview.setTool( PhysicsPreview::Tool::Prop );  return true;
	case Qt::Key_U:
		// release every pin at once. Pins accumulate, and hunting each one down
		// with the cursor to undo it is the tedium this exists to remove.
		physicsPreview.unpinAll();
		emit gizmoStatus( tr( "All pins released" ) );
		update();
		return true;
	case Qt::Key_C:
		physicsPreview.clearProps();
		setCollisionPreview( physicsPreview.soup() );
		update();
		return true;
	case Qt::Key_Space:
		physicsPreview.setPaused( !physicsPreview.paused() );
		return true;
	case Qt::Key_Period:
		// single step, so a pop can be watched a frame at a time. Only meaningful
		// while paused, and stepping a running sim would just be a stutter.
		if ( physicsPreview.paused() ) {
			physicsPreview.setPaused( false );
			physicsPreview.step( 1.0f / 60.0f );
			physicsPreview.setPaused( true );
			setCollisionPreview( physicsPreview.soup() );
			update();
		}
		return true;
	case Qt::Key_F:
		physicsPreview.freeze();
		return true;
	case Qt::Key_G:
		physicsPreview.setGravityEnabled( !physicsPreview.gravityEnabled() );
		return true;
	case Qt::Key_R:
		physicsPreview.reset();
		setCollisionPreview( physicsPreview.soup() );
		update();
		return true;
	case Qt::Key_Escape:
		setPhysicsSimMode( false );
		return true;
	}
	return false;
}

//! Write the simulated pose back to the nodes the bodies are bound to.
int GLView::physicsCapturePose()
{
	if ( !physicsPreview.active() || !model || !scene )
		return 0;

	auto worldTransform = [this]( int block ) {
		const QModelIndex iBlock = model->getBlockIndex( block );
		if ( Node * node = scene->getNode( model, iBlock ) )
			return node->worldTrans();
		Transform local( model, iBlock );
		const int parent = model->getParent( block );
		if ( parent >= 0 )
			if ( Node * parentNode = scene->getNode( model, model->getBlockIndex( parent ) ) )
				return parentNode->worldTrans() * local;
		return local;
	};

	struct Placement { int block; Transform local; };
	QVector<Placement> writes;
	const int bodies = physicsPreview.bodyCount();
	for ( int i = 0; i < bodies; i++ ) {
		const int block = physicsPreview.bodyNode( i );
		if ( block < 0 || !model->getBlockIndex( block ).isValid() )
			continue;
		Quat dq;
		Vector3 dt;
		if ( !physicsPreview.bodyDelta( i, dq, dt ) )
			continue;

		Transform delta;
		delta.rotation.fromQuat( dq );
		delta.translation = dt;
		delta.scale = 1.0f;

		const Transform world = delta * worldTransform( block );
		const int parent = model->getParent( block );
		const Transform parentWorld = ( parent >= 0 ) ? worldTransform( parent ) : Transform();
		writes.append( { block, parentWorld.inverted() * world } );
	}
	if ( writes.isEmpty() )
		return 0;

	// snapshot undo, as the other structural pose operations use: capturing is
	// occasional, and being able to take it back is worth more than the reload
	nifSnapshotOp( model, tr( "Capture simulated pose" ), [&]() {
		for ( const Placement & p : std::as_const( writes ) ) {
			const QModelIndex iB = model->getBlockIndex( p.block );
			if ( !iB.isValid() )
				continue;
			Matrix m = p.local.rotation;
			model->set<Matrix>( iB, "Rotation", m );
			model->set<Vector3>( iB, "Translation", p.local.translation );
		}
	} );
	return int( writes.size() );
}

void GLView::setCollisionPreview( const QVector<Vector3> & triangleSoup )
{
	collisionPreviewSoup = triangleSoup;
	update();
}

void GLView::clearCollisionPreview()
{
	if ( collisionPreviewSoup.isEmpty() )
		return;
	collisionPreviewSoup.clear();
	update();
}

void GLView::setRiggingDonorPreview( const QVector<Vector3> & triangleSoup )
{
	riggingDonorPreviewSoup = triangleSoup;
	update();
}

void GLView::setRiggingDonorPreviewStyle( bool filled, bool wireframe, float opacity )
{
	riggingDonorPreviewFilled = filled;
	riggingDonorPreviewWireframe = wireframe;
	riggingDonorPreviewOpacity = qBound( 0.02f, opacity, 0.95f );
	update();
}

void GLView::clearRiggingDonorPreview()
{
	if ( riggingDonorPreviewSoup.isEmpty() )
		return;
	riggingDonorPreviewSoup.clear();
	update();
}

//! Per-face lambert shading from a fixed world-space light, baked once per
//! rebuild. A single flat colour would collapse the preview into an unreadable
//! silhouette; the draw itself stays a plain coloured triangle soup.
static void shadeSessionSoup( const QVector<Vector3> & soup, float alpha,
	QVector<FloatVector4> & out )
{
	out.clear();
	out.reserve( soup.size() );
	static const Vector3 lightDir = Vector3( 0.35f, -0.45f, 0.82f ).normalize();
	const FloatVector4 base( 0.46f, 0.54f, 0.62f, 1.0f );
	for ( qsizetype i = 0; i + 2 < soup.size(); i += 3 ) {
		Vector3 normal = Vector3::crossproduct( soup.at( i + 1 ) - soup.at( i ),
			soup.at( i + 2 ) - soup.at( i ) );
		if ( normal.squaredLength() > 0.0f )
			normal.normalize();
		const float shade = 0.45f
			+ 0.55f * std::fabs( Vector3::dotproduct( normal, lightDir ) );
		FloatVector4 color = base * shade;
		color[3] = alpha;
		out << color << color << color;
	}
}

void GLView::setSessionDocumentPreview( const QVector<Vector3> & triangleSoup,
	const QVector<Vector3> & ghostSoup )
{
	sessionDocumentPreviewSoup = triangleSoup;
	shadeSessionSoup( sessionDocumentPreviewSoup, 1.0f, sessionDocumentPreviewColors );
	sessionDocumentGhostSoup = ghostSoup;
	// 0.32 reads as "there, but not the thing you are working on" — solid enough
	// to place a limb against, faint enough that the primary stays legible
	// through it.
	shadeSessionSoup( sessionDocumentGhostSoup, 0.32f, sessionDocumentGhostColors );
	update();
}

//! The PRIMARY document's own eye and see-through disc:
//! The other rows in Loaded NIFs are hidden by being left out of the render list and ghosted by being drawn as
//! a translucent soup.
void GLView::setPrimaryDisplayMode( bool visible, bool ghost )
{
	if ( primaryHidden == !visible && primaryGhosted == ghost )
		return;
	primaryHidden = !visible;
	primaryGhosted = ghost;
	if ( scene ) {
		scene->hideAll = primaryHidden;
		scene->ghostAll = primaryGhosted;
	}
	update();
}

//! A name that says WHICH one, when a rig carries several of the same effect.
static QString qualifiedEffectName( Node * node, QSet<QString> & used )
{
	QString name = node->getName();
	if ( name.isEmpty() )
		name = QStringLiteral( "Effect" );

	Node * up = node->parentNode();
	while ( used.contains( name ) && up ) {
		const QString pn = up->getName();
		if ( !pn.isEmpty() && !name.startsWith( pn ) )
			name = pn + QLatin1Char( '_' ) + name;
		up = up->parentNode();
	}
	// Ancestors exhausted and still colliding: count, so the name is at least
	// unique even when the hierarchy cannot distinguish it.
	const QString base = name;
	for ( int n = 2; used.contains( name ); n++ )
		name = QStringLiteral( "%1_%2" ).arg( base ).arg( n );

	used.insert( name );
	return name;
}

//! Shared body of the two bakes: one Scene in, captures out.
static QVector<GLView::BakedEffect> bakeSceneEffects( Scene * scene, const Vector3 & viewAxis,
	bool wantArcs, bool wantParticles )
{
	QVector<GLView::BakedEffect> out;
	if ( !scene )
		return out;
	QSet<QString> usedNames;

	/* Walked off the scene's node list rather than Scene::pendingBolts, because
	 * that queue is filled during drawShapes and cleared at the end of it — it is
	 * only non-empty mid-frame. Node::procLightning is there whenever the node is.
	 */
	for ( Node * node : scene->nodes.list() ) {
		if ( !node )
			continue;

		if ( wantArcs && node->lightning() ) {
			GLView::BakedEffect arc;
			arc.tint = Color4( 1.0f, 1.0f, 1.0f, 1.0f );
			QVector<FloatVector4> cols;
			if ( node->lightning()->bakeRibbon( viewAxis, arc.tris, arc.uvs, arc.tint, &cols ) ) {
				arc.cols.reserve( cols.size() );
				for ( const FloatVector4 & c : cols )
					arc.cols.append( Color4( c[0], c[1], c[2], c[3] ) );
				arc.shaderProperty = node->lightning()->shaderProperty();
				arc.name = qualifiedEffectName( node, usedNames );
				out.append( arc );
			}
		}

		if ( wantParticles ) {
			if ( Particles * p = dynamic_cast<Particles *>( node ) ) {
				GLView::BakedEffect spr;
				spr.fromParticles = true;
				spr.tint = Color4( 1.0f, 1.0f, 1.0f, 1.0f );
				if ( p->bakeSprites( viewAxis, spr.tris, spr.uvs, spr.cols ) ) {
					spr.shaderProperty = p->shaderProperty();
					spr.alphaProperty = p->alphaProperty();
					spr.name = qualifiedEffectName( node, usedNames );
					out.append( spr );
				}
			}
		}
	}
	return out;
}

QVector<GLView::BakedEffect> GLView::bakeLightningArcs( const Vector3 & viewAxis )
{
	return bakeSceneEffects( scene, viewAxis, true, false );
}

QVector<GLView::BakedEffect> GLView::bakeParticles( const Vector3 & viewAxis )
{
	return bakeSceneEffects( scene, viewAxis, false, true );
}

//! The Scene that draws one workspace document, made on first use.
Scene * GLView::workspaceSceneFor( NifModel * model )
{
	if ( !model || model->getBlockCount() == 0 || !scene )
		return nullptr;
	Scene *& ws = workspaceScenes[model];
	if ( !ws ) {
		// Counted, because "does this document have a Scene" cannot answer the question anyone actually has:
		// this function BUILDS one when it is missing, so the answer is always yes and a check asking it
		// passes over the bug as happily as over the fix.
		workspaceSceneBuilds[model]++;
		// A secondary's Scene had NO connection to its own model:
		// The primary is kept current by GLView::dataChanged calling Scene::update; a workspace preview was
		// built once by Scene::make and never told anything again, so editing a secondary file left its
		// preview showing the bytes it was loaded from.
		connect( model, &QAbstractItemModel::dataChanged, this,
			[this, model]( const QModelIndex &, const QModelIndex & ) {
				workspaceScenesStale.insert( model );
				// Deferred, and never from the draw path:
				// Rebuilding a secondary Scene from inside paintGL killed the process outright — the
				// workspace-merge harness went from 18 green checks to a 0-byte log, because the crash
				// happened before QTextStream flushed.
				if ( !workspaceStaleFlushQueued ) {
					workspaceStaleFlushQueued = true;
					QTimer::singleShot( 0, this, &GLView::flushStaleWorkspaceScenes );
				}
			} );
		connect( model, &QObject::destroyed, this, [this, model]() {
			workspaceScenesStale.remove( model );
			if ( workspaceSkeletonModel == model )
				setWorkspaceSkeleton( nullptr );
		} );
		ws = new Scene( textures );
		// borrow, never construct: a second Renderer on this context has its own idea of which shader program
		// is bound, and the two caches disagreeing empties the WHOLE frame — primary and grid included.
		ws->borrowRenderer( scene->renderer );
		QSettings settings;
		ws->updateSettings( settings );
		ws->make( model );
		// Baseline for telling a structural edit from a value edit later.
		workspaceSceneBlockCount.insert( model, model->getBlockCount() );
	}
	// mirror the primary's render options so a secondary does not ignore the
	// lighting, wireframe or backface settings the user just changed
	ws->options = scene->options;
	ws->visMode = scene->visMode;
	ws->selecting = 0;
	ws->showRefraction = scene->showRefraction;
	ws->showParticles = scene->showParticles;
	return ws;
}

//! Re-read the secondaries whose files were edited, outside the draw path.
void GLView::flushStaleWorkspaceScenes()
{
	workspaceStaleFlushQueued = false;
	if ( workspaceScenesStale.isEmpty() )
		return;
	const QSet<NifModel *> stale = workspaceScenesStale;
	workspaceScenesStale.clear();
	for ( NifModel * model : stale ) {
		Scene * ws = workspaceScenes.value( model, nullptr );
		if ( !ws )
			continue;		// no Scene yet: make() will read the current state

		// Two kinds of change, two costs:
		// Scene::update refreshes the nodes a Scene ALREADY has.
		const int was = workspaceSceneBlockCount.value( model, -1 );
		const int now = model->getBlockCount();
		if ( was != now ) {
			workspaceScenes.remove( model );
			workspaceSceneBlockCount.remove( model );
			delete ws;
			continue;
		}
		ws->update( model, QModelIndex() );
		ws->transformDirty = true;
	}
	// A pose read from a rebuilt scene is a different pose.
	workspaceSkeletonFingerprint = std::numeric_limits<double>::quiet_NaN();
	update();
}

//! Every named node's transform, relative to the skeleton's own root. Root-relative rather than world, so a
//! marked file whose root carries an offset does not shift everything that snaps to it.
static QHash<QString, Transform> skeletonPoseOf( Scene * sc )
{
	QHash<QString, Transform> out;
	if ( !sc )
		return out;
	Transform rootInv;
	if ( !sc->roots.list().isEmpty() ) {
		if ( Node * r = sc->roots.list().first() )
			rootInv = r->worldTrans().inverted();
	}
	for ( Node * n : sc->nodes.list() ) {
		if ( !n )
			continue;
		const QString name = n->getName();
		if ( name.isEmpty() || out.contains( name ) )
			continue;
		out.insert( name, rootInv * n->worldTrans() );
	}
	return out;
}

//! Cheap "has the pose moved" signature:
//! Without this, marking a skeleton would force a full transform propagation of every workspace scene on every
//! frame. Summed rather than ordered, so QHash iteration order cannot affect it.
static double skeletonPoseFingerprint( const QHash<QString, Transform> & pose )
{
	double f = double( pose.size() );
	for ( auto it = pose.constBegin(); it != pose.constEnd(); ++it ) {
		const Transform & t = it.value();
		const float * r = t.rotation.data();
		f += double( t.translation[0] ) + double( t.translation[1] ) * 3.0
		   + double( t.translation[2] ) * 7.0 + double( r[0] ) * 11.0
		   + double( r[4] ) * 13.0 + double( r[8] ) * 17.0 + double( t.scale ) * 19.0;
	}
	return f;
}

void GLView::setWorkspaceSkeleton( NifModel * model )
{
	if ( workspaceSkeletonModel == model )
		return;
	workspaceSkeletonModel = model;
	// Force the next applyWorkspaceSkeleton to push, including the unmark case
	// where the pose it has to push is "none".
	workspaceSkeletonFingerprint = std::numeric_limits<double>::quiet_NaN();
	update();
}

void GLView::setWorkspaceFollower( NifModel * model, bool follow )
{
	if ( !model )
		return;
	const bool already = isWorkspaceFollower( model );
	if ( already == follow )
		return;
	if ( follow ) {
		workspaceFollowerModels.append( QPointer<NifModel>( model ) );
	} else {
		for ( int i = workspaceFollowerModels.size() - 1; i >= 0; i-- )
			if ( workspaceFollowerModels.at( i ).data() == model )
				workspaceFollowerModels.removeAt( i );
	}
	// Both fingerprints, because the follower set is what decides WHICH path runs.
	workspaceFollowFingerprint = std::numeric_limits<double>::quiet_NaN();
	workspaceSkeletonFingerprint = std::numeric_limits<double>::quiet_NaN();
	update();
}

Scene * GLView::workspaceSceneOf( NifModel * model )
{
	if ( !model || ( scene && scene->nifModel == model ) )
		return scene;
	return workspaceScenes.value( model, nullptr );
}

bool GLView::isWorkspaceFollower( const NifModel * model ) const
{
	if ( !model )
		return false;
	for ( const QPointer<NifModel> & p : workspaceFollowerModels )
		if ( p.data() == model )
			return true;
	return false;
}

int GLView::workspaceFollowerCount()
{
	for ( int i = workspaceFollowerModels.size() - 1; i >= 0; i-- )
		if ( !workspaceFollowerModels.at( i ) )
			workspaceFollowerModels.removeAt( i );
	return int( workspaceFollowerModels.size() );
}

//! The per-document half of the snap: only the documents that asked for it move.
bool GLView::applyPoseFollowers( const Transform & viewTrans )
{
	if ( workspaceFollowerCount() == 0 )
		return false;

	Scene * src = nullptr;
	if ( workspaceSkeletonModel ) {
		src = ( scene->nifModel == workspaceSkeletonModel )
			? scene : workspaceSceneFor( workspaceSkeletonModel );
	} else if ( scene->nifModel && AnimSetup::hasBoneHierarchy( scene->nifModel ) ) {
		src = scene;
	}

	QHash<QString, Transform> pose;
	if ( src ) {
		// the skeleton is never a follower of itself, and it has to be posed
		// before it can be read
		src->skeletonOverride.clear();
		src->transformDirty = true;
		src->transform( viewTrans, time );
		pose = skeletonPoseOf( src );
	}

	// The signature covers the pose AND the follower set, because either can move without the other: dragging
	// a bone changes the pose, ticking a row changes who gets it.
	double signature = skeletonPoseFingerprint( pose );
	for ( const QPointer<NifModel> & p : workspaceFollowerModels )
		signature += double( quintptr( p.data() ) % 1000003u ) * 23.0;
	if ( !std::isnan( workspaceFollowFingerprint ) && signature == workspaceFollowFingerprint )
		return true;
	workspaceFollowFingerprint = signature;

	auto give = [&]( Scene * sc ) {
		if ( !sc || sc == src )
			return;
		const QHash<QString, Transform> & want =
			isWorkspaceFollower( sc->nifModel ) ? pose : QHash<QString, Transform>();
		sc->skeletonOverride = want;
		sc->transformDirty = true;
	};
	give( scene );
	for ( auto it = workspaceScenes.begin(); it != workspaceScenes.end(); ++it )
		give( it.value() );
	// The skull path must re-push from scratch if it ever takes over again.
	workspaceSkeletonFingerprint = std::numeric_limits<double>::quiet_NaN();
	return true;
}

void GLView::applyWorkspaceSkeleton( const Transform & viewTrans )
{
	if ( !scene )
		return;

	// Per-document followers take precedence over the skull's all-documents
	// behaviour, and exist only while something is marked.
	if ( applyPoseFollowers( viewTrans ) )
		return;

	auto pushToEveryOtherScene = [&]( Scene * skip, const QHash<QString, Transform> & pose ) {
		if ( scene != skip ) {
			scene->skeletonOverride = pose;
			scene->transformDirty = true;
		}
		for ( auto it = workspaceScenes.begin(); it != workspaceScenes.end(); ++it ) {
			if ( it.value() && it.value() != skip ) {
				it.value()->skeletonOverride = pose;
				it.value()->transformDirty = true;
			}
		}
	};

	// Nothing marked: put everything back, once, then stay out of the way. This is
	// the opt-in — with no skeleton marked not one transform is computed differently
	// from before the feature existed.
	if ( !workspaceSkeletonModel ) {
		if ( !std::isnan( workspaceSkeletonFingerprint ) )
			return;
		pushToEveryOtherScene( nullptr, QHash<QString, Transform>() );
		workspaceSkeletonFingerprint = 0.0;
		return;
	}

	Scene * src = ( scene->nifModel == workspaceSkeletonModel )
		? scene : workspaceSceneFor( workspaceSkeletonModel );
	if ( !src )
		return;

	// The skeleton itself never snaps to anything, and it must be posed before it
	// can be read.
	src->skeletonOverride.clear();
	src->transformDirty = true;
	src->transform( viewTrans, time );

	const QHash<QString, Transform> pose = skeletonPoseOf( src );
	const double fingerprint = skeletonPoseFingerprint( pose );
	if ( std::isnan( workspaceSkeletonFingerprint ) || fingerprint != workspaceSkeletonFingerprint ) {
		workspaceSkeletonFingerprint = fingerprint;
		pushToEveryOtherScene( src, pose );
	}
}

Vector3 GLView::viewForwardAxis() const
{
	// Matches ProcLightningController::drawPreview exactly, so "bake what I am
	// looking at" and the live preview cannot disagree about which way is forward.
	if ( !scene )
		return Vector3( 0.0f, -1.0f, 0.0f );
	return scene->view.rotation.inverted() * Vector3( 0.0f, 0.0f, 1.0f );
}

bool GLView::hasLiveScene( NifModel * model ) const
{
	if ( !model )
		return scene != nullptr;
	if ( scene && scene->nifModel == model )
		return true;
	return workspaceScenes.value( model, nullptr ) != nullptr;
}

QVector<GLView::BakedEffect> GLView::bakeEffects( NifModel * model, const Vector3 & viewAxis )
{
	Scene * sc = nullptr;
	if ( !model || ( scene && scene->nifModel == model ) )
		sc = scene;
	else
		sc = workspaceScenes.value( model, nullptr );
	return bakeSceneEffects( sc, viewAxis, true, true );
}

void GLView::clearWorkspaceScenes()
{
	qDeleteAll( workspaceScenes );
	workspaceScenes.clear();
	workspaceSceneBlockCount.clear();
	workspaceRenderOrder.clear();
}

/*! \param models  documents to draw, in order
 *  \param keepScene  documents that must keep a Scene without being drawn
 *
 *  THE TWO ARE NOT THE SAME QUESTION, and conflating them moved geometry.
 *  Ghosting a document renders it as a flat soup instead of a Scene, which took
 *  it out of `models` and deleted its Scene — and a skinned mesh in ANOTHER
 *  document resolves its bones against that Scene. So ticking "show
 *  semi-transparent" on a body dropped the helmet skinned to it back to bind
 *  pose, floating above the head. A display toggle moved geometry, in a file it
 *  was not applied to.
 *
 *  Scene lifetime is now "is this document still loaded", which is what it always
 *  meant; the render list is only about drawing.
 */
void GLView::setWorkspaceRenderModels( const QVector<NifModel *> & models,
	const QVector<NifModel *> & keepScene )
{
	// drop the Scenes of documents that left the workspace; a Scene holds
	// compiled geometry and texture references, so keeping one for a closed
	// document would be a leak that also pins its textures
	for ( auto it = workspaceScenes.begin(); it != workspaceScenes.end(); ) {
		if ( models.contains( it.key() ) || keepScene.contains( it.key() ) ) {
			it++;
			continue;
		}
		workspaceSceneBlockCount.remove( it.key() );
		delete it.value();
		it = workspaceScenes.erase( it );
	}
	workspaceRenderOrder = models;
	update();
}

void GLView::clearSessionDocumentPreview()
{
	if ( sessionDocumentPreviewSoup.isEmpty() && sessionDocumentGhostSoup.isEmpty() )
		return;
	sessionDocumentPreviewSoup.clear();
	sessionDocumentPreviewColors.clear();
	sessionDocumentGhostSoup.clear();
	sessionDocumentGhostColors.clear();
	update();
}

void GLView::setRiggingWeightPreview( const QVector<Vector3> & triangleSoup,
	const QVector<FloatVector4> & colors )
{
	if ( triangleSoup.size() != colors.size() ) {
		clearRiggingWeightPreview();
		return;
	}
	riggingWeightPreviewSoup = triangleSoup;
	riggingWeightPreviewColors = colors;
	update();
}

void GLView::setRiggingWeightPreviewColors( const QVector<FloatVector4> & colors )
{
	if ( colors.size() != riggingWeightPreviewSoup.size() )
		return;
	riggingWeightPreviewColors = colors;
	update();
}

void GLView::clearRiggingWeightPreview()
{
	if ( riggingWeightPreviewSoup.isEmpty() && riggingWeightPreviewColors.isEmpty() )
		return;
	riggingWeightPreviewSoup.clear();
	riggingWeightPreviewColors.clear();
	update();
}

void GLView::setRiggingWeightPaintMode( bool enabled, int targetBlock, int brushMode,
	float radius, float paintWeight, float strength )
{
	/* Physics Sim is exclusive with every other viewport mode, and the rule
	 * lives here rather than in the mode menu's handlers: two of the six
	 * already forgot it, which left the sim running underneath Pose Mode.
	 */
	if ( enabled && physicsPreview.active() )
		setPhysicsSimMode( false );
	if ( enabled && vertexPaintMode )
		setVertexPaintMode( false );
	if ( enabled && segmentPaintMode )
		setSegmentPaintMode( false );
	if ( enabled && ( !model || !scene || targetBlock < 0 || !shapeForBlock( targetBlock ) ) )
		enabled = false;
	const bool wasEnabled = riggingWeightPaintMode;

	riggingWeightPaintTarget = enabled ? targetBlock : -1;
	riggingWeightPaintBrushMode = qBound( 0, brushMode, 3 );
	riggingWeightPaintRadius = qBound( 4.0f, radius, 400.0f );
	riggingWeightPaintWeight = qBound( 0.0f, paintWeight, 1.0f );
	riggingWeightPaintStrength = qBound( 0.0f, strength, 1.0f );
	riggingWeightPaintProjectionValid = false;
	riggingWeightPaintScreen.clear();
	riggingWeightPaintCandidates.clear();

	if ( enabled && !wasEnabled ) {
		// Weight Paint shares Edit Mode's complete element-selection engine.
		// Enter it on the paint target, then keep Weight Paint as the public mode
		// while Tab/the toolbar brush button switches the active tool.
		if ( editMode )
			setEditMode( false );
		QModelIndex target = model->getBlockIndex( targetBlock );
		scene->currentBlock = target;
		scene->currentIndex = target.sibling( target.row(), 0 );
		setEditMode( true );
		if ( !editMode ) {
			riggingWeightPaintTarget = -1;
			return;
		}
		editShapeBlocks.clear();
		editShapeBlocks.insert( targetBlock );
		editShapeBlock = targetBlock;
		scene->restPoseBlock = targetBlock;
		scene->transformDirty = true;	// rest-pose switch changes worldTrans derivation
		for ( int i = pickedElems.size() - 1; i >= 0; i-- )
			if ( pickedElems.at( i ).shapeBlock != targetBlock )
				pickedElems.remove( i );

		riggingWeightPaintMode = true;
		// Weight Paint always operates on the evaluated surface, even when the
		// user's normal Edit Mode preference is Raw Bind Position.
		scene->options.setFlag( Scene::DoSkinning, true );
		if ( Shape * shape = shapeForBlock( targetBlock ) )
			shape->updateBoneTransforms();
		refreshPickedElementPositions();
		riggingWeightPaintBrushEnabled = true;
		boxSelecting = false;
		boxSelectDrag = false;
		circleSelecting = false;
		circlePainting = circleErasing = false;
		riggingWeightPaintPos = QPointF( mapFromGlobal( QCursor::pos() ) );
		setCursor( Qt::BlankCursor );
	} else if ( !enabled && wasEnabled ) {
		if ( riggingWeightPaintStroke )
			emit riggingWeightStrokeEnded( false );
		riggingWeightPaintStroke = false;
		riggingWeightPaintMode = false;
		riggingWeightPaintBrushEnabled = false;
		unsetCursor();
		if ( editMode )
			setEditMode( false );
	}

	if ( wasEnabled != riggingWeightPaintMode ) {
		emit riggingWeightPaintBrushChanged( riggingWeightPaintBrushActive() );
		emit riggingWeightPaintModeChanged( enabled );
	}
	if ( riggingWeightPaintMode )
		emit gizmoStatus( riggingWeightPaintBrushEnabled
			? tr( "Weight Paint - Brush: LMB paints, wheel = zoom, RMB = menu, Tab = Object Mode, Esc = done" )
			: tr( "Weight Paint - Select: 1/2/3 vertex/edge/face, Ctrl+X fills, Tab = brush" ) );
	update();
}

// ---- Pose Mode -------------------------------------------------------------

void GLView::setSkeletonIsolated( const QSet<int> & bones )
{
	skeletonIsolated = bones;
	refreshPoseBones();
	update();
}

void GLView::setSkeletonView( bool on )
{
	const bool changed = ( skeletonView != on );
	skeletonView = on;
	// Deliberately NOT a changed-only guard.
	if ( changed || on ) {
		// The bone set differs between the two modes (skin bones vs every node),
		// so it is rebuilt on the way in AND on the way out.
		refreshPoseBones();
		update();
	}
}

void GLView::refreshPoseBones()
{
	poseBones.clear();
	poseHoverBone = -1;
	if ( !model )
		return;

	// A skeleton.nif has no skinned shape at all, so the union below comes back empty and nothing would draw —
	// on a file that is nothing BUT bones.
	if ( skeletonView ) {
		QSet<int> nodes;
		for ( int b = 0; b < model->getBlockCount(); b++ ) {
			QModelIndex idx = model->getBlockIndex( b );
			if ( !model->blockInherits( idx, "NiAVObject" ) )
				continue;
			if ( model->blockInherits( idx, "NiTriBasedGeom" ) || model->blockInherits( idx, "BSTriShape" ) )
				continue;
			nodes.insert( b );
		}
		if ( !skeletonIsolated.isEmpty() )
			nodes.intersect( skeletonIsolated );
		if ( !nodes.isEmpty() ) {
			poseBones = nodes.values();
			std::sort( poseBones.begin(), poseBones.end() );
			refreshPoseBoneSize();
			return;
		}
	}

	// union of the bones every skinned shape references
	QSet<int> bones;
	QSet<int> deforming;
	for ( int b = 0; b < model->getBlockCount(); b++ ) {
		QModelIndex iShape = model->getBlockIndex( b );
		if ( !model->blockInherits( iShape, "NiAVObject" ) )
			continue;
		int skin = model->getLink( iShape, "Skin" );
		if ( skin < 0 )
			continue;
		QModelIndex iBones = model->getIndex( model->getBlockIndex( skin ), "Bones" );
		for ( int r = 0; r < model->rowCount( iBones ); r++ ) {
			int node = model->getLink( model->getIndex( iBones, r ) );
			if ( node >= 0 ) { bones.insert( node ); deforming.insert( node ); }
		}
	}
	// filter 1 = deforming only (all found bones already deform, kept for parity);
	// filter 2 = face sculpt bones. For a readable skeleton we also want the
	// PARENT chain of each kept bone so the connections have something to attach
	// to, so add ancestors up to the common root as draw-only context.
	QSet<int> keep;
	for ( int n : bones ) {
		const QString name = model->get<QString>( model->getBlockIndex( n ), "Name" );
		bool take = true;
		if ( poseBoneFilterMode == 2 )   // face sculpt: all skin_bone_* (C/L/R)
			take = name.startsWith( QLatin1String( "skin_bone_" ) );
		if ( take )
			keep.insert( n );
	}
	if ( keep.isEmpty() )       // filter emptied the set — fall back to all bones
		keep = bones;
	// include ancestors so parenting lines connect
	QSet<int> withParents = keep;
	for ( int n : keep ) {
		int p = model->getParent( n );
		while ( p >= 0 && !withParents.contains( p ) ) {
			QModelIndex ip = model->getBlockIndex( p );
			if ( !model->blockInherits( ip, "NiNode" ) )
				break;
			withParents.insert( p );
			p = model->getParent( p );
		}
	}
	if ( skeletonView && !skeletonIsolated.isEmpty() )
		withParents.intersect( skeletonIsolated );
	poseBones = withParents.values();
	std::sort( poseBones.begin(), poseBones.end() );

	refreshPoseBoneSize();
}

//! Characteristic bone length = median nearest-neighbour distance among the drawn bones. Facial rigs are a
//! dense cluster of tiny bones; body rigs are spread out.
void GLView::refreshPoseBoneSize()
{
	const float s = characteristicBoneSize( poseBones );
	if ( s > 0.0f )
		poseBoneSize = s;
}

//! The law itself, against an arbitrary drawn set:
//! Extracted from refreshPoseBoneSize() so the Overlays armature sizes its bones by exactly the same rule as
//! the Pose Mode / Skeleton Manager one.
float GLView::characteristicBoneSize( const QVector<int> & drawn ) const
{
	if ( !scene || !model || drawn.size() < 2 )
		return -1.0f;
	QVector<Vector3> pos;
	pos.reserve( drawn.size() );
	for ( int b : drawn )
		if ( Node * n = scene->getNode( model, model->getBlockIndex( b ) ) )
			pos.append( n->worldTrans().translation );
	QVector<float> nn;
	for ( int i = 0; i < pos.size(); i++ ) {
		float best = -1.0f;
		for ( int j = 0; j < pos.size(); j++ ) {
			if ( i == j ) continue;
			float d = ( pos[i] - pos[j] ).length();
			if ( d > 1e-4f && ( best < 0 || d < best ) )
				best = d;
		}
		if ( best > 0 )
			nn.append( best );
	}
	if ( nn.isEmpty() )
		return -1.0f;
	std::sort( nn.begin(), nn.end() );
	return qMax( 0.5f, nn.at( nn.size() / 2 ) * 0.6f );
}

Vector3 GLView::poseBoneTail( int boneBlock ) const
{
	return boneTailIn( boneBlock, poseBones, poseBoneSize * 2.0f );
}

Vector3 GLView::boneTailIn( int boneBlock, const QVector<int> & drawn, float cap ) const
{
	// The bone is drawn as a short shape from its head toward its tail, with the length CAPPED to the
	// characteristic bone size so a bone parented to a far-off root doesn't stretch across the screen.
	Node * n = scene ? scene->getNode( model, model->getBlockIndex( boneBlock ) ) : nullptr;
	if ( !n )
		return Vector3();
	const Vector3 head = n->worldTrans().translation;

	Vector3 sum;
	int count = 0;
	for ( int c : model->getChildLinks( boneBlock ) ) {
		if ( !drawn.contains( c ) )
			continue;
		if ( Node * cn = scene->getNode( model, model->getBlockIndex( c ) ) ) {
			sum += cn->worldTrans().translation;
			count++;
		}
	}
	Vector3 dir;
	if ( count > 0 )
		dir = ( sum / float( count ) ) - head;      // toward children
	else
		dir = n->worldTrans().rotation * Vector3( 0, 1, 0 );  // leaf: local +Y

	float len = dir.length();
	if ( len < 1e-4f )
		return head + Vector3( 0, 0, cap );          // degenerate; nominal up
	return head + dir * ( qMin( len, cap ) / len );
}

void GLView::capturePoseRest()
{
	poseRestPose.clear();
	if ( !model )
		return;
	for ( int b : poseBones ) {
		QModelIndex iB = model->getBlockIndex( b );
		if ( iB.isValid() )
			poseRestPose.insert( b, Transform( model, iB ) );
	}
}

void GLView::poseResetBone( int block, int channels )
{
	if ( !model || poseRestPose.isEmpty() || channels == 0 )
		return;

	QList<int> targets;
	if ( block >= 0 )
		targets << block;
	else
		targets = poseRestPose.keys();

	// Snapshot undo (like the other structural pose ops): straightforward and
	// guaranteed correct — reset is occasional, so the reload is not a concern.
	nifSnapshotOp( model, tr( "Reset pose" ), [&]() {
		for ( int b : targets ) {
			auto rest = poseRestPose.constFind( b );
			if ( rest == poseRestPose.constEnd() )
				continue;
			QModelIndex iB = model->getBlockIndex( b );
			if ( !iB.isValid() )
				continue;
			if ( channels & 1 ) {   // rotation
				Matrix m = rest->rotation;
				model->set<Matrix>( iB, "Rotation", m );
			}
			if ( channels & 2 )     // location
				model->set<Vector3>( iB, "Translation", rest->translation );
			if ( channels & 4 )     // scale
				model->set<float>( iB, "Scale", rest->scale );
		}
	} );

	if ( scene )
		scene->transformDirty = true;
	update();
	emit gizmoStatus( tr( "Reset %1 bone(s)" ).arg( targets.size() ) );
}

extern QString wwFlipBoneName( const QString & name );

// rest transforms captured on pose-mode entry, keyed by bone NAME (the key OS
// pose XML uses); falls back to nothing when a bone wasn't captured
QHash<QString, Transform> GLView::poseRestByName() const
{
	QHash<QString, Transform> byName;
	if ( !model )
		return byName;
	for ( auto it = poseRestPose.constBegin(); it != poseRestPose.constEnd(); ++it ) {
		const QString nm = model->get<QString>( model->getBlockIndex( it.key() ), "Name" );
		if ( !nm.isEmpty() )
			byName.insert( nm, it.value() );
	}
	return byName;
}

int GLView::poseImportOutfitStudio( const QString & path, float blend, QString * error )
{
	int applied = 0, missing = 0;
	if ( !AnimSetup::applyOutfitStudioPose( model, path, poseRestByName(), blend,
	                                        &applied, &missing, error ) )
		return 0;
	if ( scene )
		scene->transformDirty = true;
	refreshPoseBones();
	update();
	emit gizmoStatus( tr( "Imported pose: %1 bone(s) posed, %2 not in this skeleton" )
		.arg( applied ).arg( missing ) );
	return applied;
}

int GLView::poseImportSam( const QString & path, float blend, QString * error, int * missingOut )
{
	int applied = 0, missing = 0;
	if ( !AnimSetup::applySamPose( model, path, blend, &applied, &missing, error ) ) {
		if ( missingOut )
			*missingOut = missing;
		return 0;
	}
	if ( missingOut )
		*missingOut = missing;
	if ( scene )
		scene->transformDirty = true;
	refreshPoseBones();
	update();
	emit gizmoStatus( tr( "Imported SAM pose: %1 bone(s) posed, %2 not in this skeleton" )
		.arg( applied ).arg( missing ) );
	return applied;
}

bool GLView::poseExportOutfitStudio( const QString & path, const QString & name, QString * error )
{
	// export diffs the current pose against the block-keyed rest captured on
	// pose-mode entry — exact, and immune to same-name bones
	return AnimSetup::writeOutfitStudioPose( model, path, name, poseRestPose, error );
}

//! The SAM export has no rest base and no pose-mode requirement.
bool GLView::poseExportSam( const QString & path, const QString & name, int * written, QString * error )
{
	return AnimSetup::writeSamPose( model, path, name, written, error );
}

int GLView::poseMirrorBone( int block )
{
	if ( !model || block < 0 )
		return -1;
	QModelIndex iSrc = model->getBlockIndex( block );
	const QString name = model->get<QString>( iSrc, "Name" );
	const QString flip = wwFlipBoneName( name );
	if ( flip == name )
		return -1;   // no L/R counterpart in the name

	// find the counterpart bone by flipped name among the posed bones
	int dst = -1;
	for ( int b : poseBones ) {
		if ( model->get<QString>( model->getBlockIndex( b ), "Name" ) == flip ) {
			dst = b;
			break;
		}
	}
	if ( dst < 0 )
		return -1;

	auto restS = poseRestPose.constFind( block );
	auto restD = poseRestPose.constFind( dst );
	if ( restS == poseRestPose.constEnd() || restD == poseRestPose.constEnd() )
		return -1;

	// Mirror the source's motion RELATIVE TO ITS REST, then apply that mirrored delta relative to the
	// counterpart's rest.
	Transform curS( model, iSrc );
	Transform deltaS = restS->inverted() * curS;         // rest-local delta

	Matrix mx;   // diag(-1,1,1)
	mx( 0, 0 ) = -1; mx( 1, 1 ) = 1; mx( 2, 2 ) = 1;
	Transform deltaM;
	deltaM.translation = Vector3( -deltaS.translation[0], deltaS.translation[1], deltaS.translation[2] );
	deltaM.rotation = mx * deltaS.rotation * mx;
	deltaM.scale = deltaS.scale;

	Transform newD = Transform( *restD ) * deltaM;

	QModelIndex iDst = model->getBlockIndex( dst );
	nifSnapshotOp( model, tr( "Mirror pose to %1" ).arg( flip ), [&]() {
		model->set<Vector3>( iDst, "Translation", newD.translation );
		model->set<Matrix>( iDst, "Rotation", newD.rotation );
		model->set<float>( iDst, "Scale", newD.scale );
	} );
	if ( scene )
		scene->transformDirty = true;
	update();
	emit gizmoStatus( tr( "Mirrored pose to %1" ).arg( flip ) );
	return dst;
}

void GLView::setPoseMode( bool enabled )
{
	/* Physics Sim is exclusive with every other viewport mode, and the rule
	 * lives here rather than in the mode menu's handlers: two of the six
	 * already forgot it, which left the sim running underneath Pose Mode.
	 */
	if ( enabled && physicsPreview.active() )
		setPhysicsSimMode( false );
	if ( enabled == poseMode )
		return;
	if ( enabled ) {
		// leave any conflicting mode, like the paint modes do
		if ( editMode )
			setEditMode( false );
		if ( vertexPaintMode )
			setVertexPaintMode( false );
		if ( segmentPaintMode )
			setSegmentPaintMode( false );
		if ( riggingWeightPaintMode )
			setRiggingWeightPaintMode( false );
		// skinning must be on so posing a bone visibly deforms the mesh
		scene->options.setFlag( Scene::DoSkinning, true );
		refreshPoseBones();
		capturePoseRest();       // the pose you loaded is the "rest" reset returns to
		poseBaked = false;
		// default the gizmo to Local so a selected bone shows its own rotation
		gizmoOrient = 1;
		poseMode = true;
		emit gizmoStatus( tr( "Pose Mode - click a bone, then G/R/S to pose it; the mesh follows. Tab = Object Mode" ) );
	} else {
		// Non-destructive: return the real bone nodes to the originals captured
		// on entry, so the saved NIF is never left altered. The pose persists
		// only via a pose file / the library. "Bake to bones" opts out.
		if ( poseNonDestructive && !poseBaked && !poseRestPose.isEmpty() )
			poseResetBone( -1, 7 );
		poseMode = false;
		poseHoverBone = -1;
		emit gizmoStatus( poseNonDestructive && !poseBaked
			? tr( "Object Mode - bones restored (pose was not baked)" ) : tr( "Object Mode" ) );
	}
	scene->transformDirty = true;
	emit poseModeChanged( poseMode );
	update();
}

int GLView::poseBoneAt( const QPointF & pos ) const
{
	if ( ( !poseMode && !skeletonView ) || poseBones.isEmpty() )
		return -1;
	// nearest bone segment (head->tail) in screen space, within a pixel radius.
	// worldToScreen works in LOGICAL pixels (width()/height()), same space as
	// the event position, so the radius is logical too — no dpr factor.
	const float pickR = 12.0f;
	float best = pickR * pickR;
	int bestBone = -1;
	for ( int b : poseBones ) {
		Node * n = scene->getNode( model, model->getBlockIndex( b ) );
		if ( !n )
			continue;
		QPointF hs, ts;
		bool ho = worldToScreen( n->worldTrans().translation, hs );
		bool to = worldToScreen( poseBoneTail( b ), ts );
		if ( !ho )
			continue;
		// distance from the click to the head point, and to the head->tail segment
		float d2 = float( QPointF::dotProduct( pos - hs, pos - hs ) );
		if ( to ) {
			QPointF ab = ts - hs;
			float len2 = float( QPointF::dotProduct( ab, ab ) );
			if ( len2 > 1e-3f ) {
				float t = qBound( 0.0f, float( QPointF::dotProduct( pos - hs, ab ) ) / len2, 1.0f );
				QPointF proj = hs + ab * t;
				d2 = qMin( d2, float( QPointF::dotProduct( pos - proj, pos - proj ) ) );
			}
		}
		if ( d2 < best ) { best = d2; bestBone = b; }
	}
	return bestBone;
}

int GLView::poseBoneProbeForTest() const
{
	// project a spatially distinct bone's head to screen (a face sculpt bone,
	// not the root at origin which overlaps others), then ask poseBoneAt to
	// resolve it — a self-consistency check for draw + pick sharing geometry
	if ( poseBones.isEmpty() )
		return -1;
	int b = poseBones.first();
	for ( int cand : poseBones ) {
		if ( model->get<QString>( model->getBlockIndex( cand ), "Name" )
				.startsWith( QLatin1String( "skin_bone_" ) ) ) {
			b = cand;
			break;
		}
	}
	Node * n = scene ? scene->getNode( model, model->getBlockIndex( b ) ) : nullptr;
	if ( !n )
		return -1;
	QPointF sp;
	if ( !worldToScreen( n->worldTrans().translation, sp ) )
		return -1;
	return poseBoneAt( sp );
}

void GLView::rebuildPoseWeights()
{
	for ( int i = 0; i < PoseWeightBuckets; i++ )
		poseWeightPts[i].clear();
	if ( !poseShowWeights || !poseMode || !model )
		return;

	// target = the bones being inspected: hover + active + selection
	QSet<int> targets = objSelection;
	if ( objActive >= 0 )
		targets.insert( objActive );
	if ( poseHoverBone >= 0 )
		targets.insert( poseHoverBone );
	if ( targets.isEmpty() )
		return;

	for ( int b = 0; b < model->getBlockCount(); b++ ) {
		QModelIndex iShape = model->getBlockIndex( b );
		if ( !model->blockInherits( iShape, "BSTriShape" ) )
			continue;
		const int skin = model->getLink( iShape, "Skin" );
		if ( skin < 0 )
			continue;
		QModelIndex iBones = model->getIndex( model->getBlockIndex( skin ), "Bones" );

		// which shape-local bone indices correspond to the target bones
		QSet<int> localTargets;
		for ( int r = 0; r < model->rowCount( iBones ); r++ )
			if ( targets.contains( model->getLink( model->getIndex( iBones, r ) ) ) )
				localTargets.insert( r );
		if ( localTargets.isEmpty() )
			continue;

		Node * sn = scene->getNode( model, iShape );
		const Transform wt = sn ? sn->worldTrans() : Transform();
		QModelIndex iVD = model->getIndex( iShape, "Vertex Data" );
		const int nv = model->rowCount( iVD );
		for ( int v = 0; v < nv; v++ ) {
			QModelIndex row = model->getIndex( iVD, v );
			QModelIndex iIdx = model->getIndex( row, "Bone Indices" );
			QModelIndex iW = model->getIndex( row, "Bone Weights" );
			if ( !iIdx.isValid() || !iW.isValid() )
				break;   // not a skinned vertex layout
			float w = 0.0f;
			for ( int k = 0; k < 4; k++ )
				if ( localTargets.contains( int( model->get<quint8>( model->getIndex( iIdx, k ) ) ) ) )
					w += model->get<float>( model->getIndex( iW, k ) );
			if ( w <= 0.001f )
				continue;
			int bucket = qBound( 0, int( w * PoseWeightBuckets ), PoseWeightBuckets - 1 );
			poseWeightPts[bucket].append( wt * model->get<Vector3>( row, "Vertex" ) );
		}
	}
}

void GLView::drawPoseWeights()
{
	if ( !poseShowWeights || !poseMode || !model )
		return;

	// rebuild only when the inspected bone set changes (hover moves, selection)
	quint64 sig = 1469598103934665603ull;
	auto mix = [&sig]( int x ) { sig = ( sig ^ quint64( x ) ) * 1099511628211ull; };
	mix( poseHoverBone );
	mix( objActive );
	for ( int s : objSelection )
		mix( s );
	if ( sig != poseWeightSig ) {
		poseWeightSig = sig;
		rebuildPoseWeights();
	}

	glDisable( GL_DEPTH_TEST );
	glDepthMask( GL_FALSE );
	scene->loadModelViewMatrix( viewTransform() );
	const float dpr = float( devicePixelRatioF() );
	// blue (weak) -> green -> red (strong) heat, brighter/larger for stronger
	static const float heat[PoseWeightBuckets][3] = {
		{ 0.30f, 0.45f, 1.00f }, { 0.20f, 0.85f, 0.95f }, { 0.30f, 0.95f, 0.35f },
		{ 0.95f, 0.85f, 0.20f }, { 1.00f, 0.35f, 0.20f }
	};
	for ( int i = 0; i < PoseWeightBuckets; i++ ) {
		if ( poseWeightPts[i].isEmpty() )
			continue;
		scene->setGLPointSize( ( 3.5f + 0.7f * i ) * dpr );
		scene->setGLColor( heat[i][0], heat[i][1], heat[i][2], 0.9f );
		scene->drawPoints( poseWeightPts[i].constData(), poseWeightPts[i].size() );
	}
	glDepthMask( GL_TRUE );
	glEnable( GL_DEPTH_TEST );
}

//! Blender's octahedral bone, as a wireframe from head to tail:
//! This is the shape that makes an armature readable: a square "collar" a short way down from the head, with
//! four edges fanning back to the head and four converging on the tail.
void GLView::drawOctahedralBone( const Vector3 & head, const Vector3 & tail, float ringAt )
{
	const Vector3 axis = tail - head;
	const float len = axis.length();
	if ( len < 1.0e-5f )
		return;
	const Vector3 dir = Vector3( axis ).normalize();

	// Any vector not parallel to dir gives a stable perpendicular frame. Picking
	// the world axis dir is LEAST aligned with avoids the degenerate cross
	// product — the same guard the procedural-lightning frames needed.
	Vector3 up( 0.0f, 0.0f, 1.0f );
	if ( fabsf( dir[2] ) > 0.9f )
		up = Vector3( 1.0f, 0.0f, 0.0f );
	Vector3 x = Vector3::crossproduct( dir, up ).normalize();
	Vector3 y = Vector3::crossproduct( dir, x ).normalize();

	const float r = len * 0.10f;
	const Vector3 collar = head + dir * ( len * qBound( 0.01f, ringAt, 0.9f ) );
	const Vector3 p[4] = { collar + x * r, collar + y * r, collar - x * r, collar - y * r };

	for ( int i = 0; i < 4; i++ ) {
		scene->drawLine( head, p[i] );				// fan back to the head
		scene->drawLine( p[i], p[( i + 1 ) & 3] );	// the collar square
		scene->drawLine( p[i], tail );				// taper to the tail
	}
}

//! The SOLID octahedron of bungo's reference picture: eight flat-lit facets.
void GLView::armatureOctahedronFaces( const Vector3 & head, const Vector3 & tail, float ringAt,
	FloatVector4 base, QVector<Vector3> & tri, QVector<FloatVector4> & col ) const
{
	const Vector3 axis = tail - head;
	const float len = axis.length();
	if ( len < 1.0e-5f )
		return;
	const Vector3 dir = Vector3( axis ).normalize();
	Vector3 up( 0.0f, 0.0f, 1.0f );
	if ( fabsf( dir[2] ) > 0.9f )
		up = Vector3( 1.0f, 0.0f, 0.0f );
	Vector3 x = Vector3::crossproduct( dir, up ).normalize();
	Vector3 y = Vector3::crossproduct( dir, x ).normalize();

	const float r = len * 0.10f;
	const Vector3 collar = head + dir * ( len * qBound( 0.01f, ringAt, 0.9f ) );
	const Vector3 p[4] = { collar + x * r, collar + y * r, collar - x * r, collar - y * r };

	const Transform vt = viewTransform();
	// Camera space: the eye looks down -Z, so a facet faces us when its normal
	// has a POSITIVE z there. The light sits up and to the left of the eye.
	const Vector3 lightCam = Vector3( 0.35f, 0.45f, 0.82f ).normalize();

	auto face = [&]( const Vector3 & a, const Vector3 & b, const Vector3 & c ) {
		Vector3 n = Vector3::crossproduct( b - a, c - a );
		if ( n.length() < 1.0e-9f )
			return;
		n.normalize();
		// Point the normal OUTWARD without trusting the winding:
		// A cross product only gives an outward normal if the three points are wound the right way round, and
		// getting that wrong here does not look wrong -- it drops every facet and the bone silently draws as a
		// wireframe.
		const Vector3 cen = ( a + b + c ) / 3.0f;
		const Vector3 outward = cen - ( head + dir * Vector3::dotproduct( cen - head, dir ) );
		if ( outward.length() > 1.0e-9f && Vector3::dotproduct( n, outward ) < 0.0f )
			n = -n;
		Vector3 nc = vt.rotation * n;
		if ( nc[2] <= 0.0f )
			return;						// facing away from the eye: drop it
		const float lambert = qMax( 0.0f, Vector3::dotproduct( nc, lightCam ) );
		const float shade = 0.42f + 0.58f * lambert;
		const FloatVector4 c4( base[0] * shade, base[1] * shade, base[2] * shade, base[3] );
		tri.append( a ); col.append( c4 );
		tri.append( b ); col.append( c4 );
		tri.append( c ); col.append( c4 );
	};

	for ( int i = 0; i < 4; i++ ) {
		const Vector3 & q0 = p[i];
		const Vector3 & q1 = p[( i + 1 ) & 3];
		face( head, q0, q1 );		// the four facets back to the head ball
		face( q0, tail, q1 );		// the four facets tapering to the tail
	}
}

//! THE ONE ARMATURE RENDERER:
//! His words: "shouldn't we improve both views (that will now be shared)?".
void GLView::drawArmature( const QVector<ArmatureBone> & bones, const ArmatureStyle & style )
{
	if ( !scene || bones.isEmpty() )
		return;

	const bool xray = style.xray;
	if ( xray )
		glDisable( GL_DEPTH_TEST );
	glDepthMask( GL_FALSE );
	scene->loadModelViewMatrix( viewTransform() );
	const float dpr = float( devicePixelRatioF() );

	// THE COLOUR LAW, once, for both callers:
	// skeletonKindColor() is the single palette function the Skeleton Manager's rows also call, so a bone and
	// its row cannot be two different colours. bungo, verbatim: "Just keep the color of the bones blue".
	auto colourOf = [&]( const ArmatureBone & b, float alpha ) {
		const QColor c = skeletonKindColor( b.kind,
			b.active ? 2 : ( b.selected ? 1 : ( b.hovered ? 3 : 0 ) ) );
		float f = 1.0f;
		if ( style.depthFade && !b.active && !b.selected && !b.hovered )
			f = 0.45f + 0.55f * qBound( 0.0f, b.fade, 1.0f );
		if ( b.pinned && !b.active && !b.selected )
			f *= 0.70f;				// a locked bone reads as held, not as chosen
		return FloatVector4( float( c.redF() ) * f, float( c.greenF() ) * f,
							 float( c.blueF() ) * f, alpha );
	};

	// ---- pass 1: the solid facets, all of them in ONE draw ----------------
	if ( style.display == ArmOctahedral ) {
		QVector<Vector3> tri;
		QVector<FloatVector4> col;
		tri.reserve( bones.size() * 24 );
		col.reserve( bones.size() * 24 );
		for ( const ArmatureBone & b : bones ) {
			if ( !b.body )
				continue;
			armatureOctahedronFaces( b.head, b.tail, 0.10f, colourOf( b, 0.88f ), tri, col );
		}
		if ( !tri.isEmpty() )
			scene->drawTriangles( tri.constData(), size_t( tri.size() ), col.constData(), true );
	}

	// ---- pass 2: the edges (and the whole shape in Stick / Wire) ----------
	// Bodies first, then stubs: the old overlay's order exactly.
	for ( int phase = 0; phase < 2; phase++ ) {
		for ( const ArmatureBone & b : bones ) {
			if ( !b.body || ( b.stub ? 0 : 1 ) != phase )
				continue;
			// 1.55 keeps Pose Mode's active bone at the 2.8 px it has always been
			// (1.8 * 1.55 = 2.79) without a second width in the style.
			scene->setGLLineWidth( ( b.active ? style.lineWidth * 1.55f : style.lineWidth ) * dpr );
			scene->setGLColor( colourOf( b, 0.95f ) );
			if ( style.display == ArmStick )
				scene->drawLine( b.head, b.tail );
			else if ( style.display == ArmWire )
				drawOctahedralBone( b.head, b.tail, 0.15f );
			else
				drawOctahedralBone( b.head, b.tail, 0.10f );
		}
	}

	// ---- pass 3: the balls. Blender draws one at the head (the joint) and a
	// smaller one at the tail; `Wire` draws only the head, which is what the
	// old overlay and the old pose armature both did.
	for ( const ArmatureBone & b : bones ) {
		if ( !b.ball )
			continue;
		scene->setGLColor( colourOf( b, 0.95f ) );
		const float ps = b.active ? style.pointSize * 1.8f
			: ( b.hovered ? style.pointSize * 1.4f : style.pointSize );
		scene->setGLPointSize( ps * dpr );
		scene->drawPoints( &b.head, 1 );
	}
	if ( style.display != ArmWire ) {
		for ( const ArmatureBone & b : bones ) {
			if ( !b.body )
				continue;
			scene->setGLColor( colourOf( b, 0.95f ) );
			const float ps = b.active ? style.pointSize * 1.8f
				: ( b.hovered ? style.pointSize * 1.4f : style.pointSize );
			scene->setGLPointSize( qMax( 1.0f, ps * 0.55f ) * dpr );
			scene->drawPoints( &b.tail, 1 );
		}
	}

	glDepthMask( GL_TRUE );
	if ( xray )
		glEnable( GL_DEPTH_TEST );
}

void GLView::setArmatureDisplay( int mode )
{
	const int m = qBound( 0, mode, int( ArmWire ) );
	if ( m == armDisplay )
		return;
	armDisplay = m;
	update();
}

void GLView::setArmatureXray( bool on )
{
	if ( on == armXray )
		return;
	armXray = on;
	update();
}

void GLView::setArmatureNames( int mode )
{
	const int m = qBound( 0, mode, 1 );
	if ( m == armNames )
		return;
	armNames = m;
	update();
}

void GLView::setSkeletonOverlayHover( int block )
{
	if ( block == skelOverlayHover )
		return;
	skelOverlayHover = block;
	emit skeletonOverlayHoverChanged( block );
	update();
}

//! The chip and search text of the Skeleton Manager, mirrored into the overlay.
void GLView::setSkeletonOverlayFilter( int chip, const QString & search )
{
	const int c = qBound( 0, chip, 3 );
	if ( c == skelOverlayChip && search == skelOverlaySearch )
		return;
	skelOverlayChip = c;
	skelOverlaySearch = search;
	skelOverlayDirty = true;
	if ( skeletonOverlay ) {
		if ( model && scene )
			refreshSkeletonOverlay();
		update();
	}
}

//! The viewport half of the two-way selection: which overlay bone is here?
int GLView::skeletonOverlayBoneAt( const QPointF & pos ) const
{
	if ( !skeletonOverlay || !model || !scene || skelOverlayBones.isEmpty() )
		return -1;
	const float pickR = 12.0f;
	float best = pickR * pickR;
	int bestBone = -1;
	for ( int b : skelOverlayBones ) {
		Node * n = scene->findNode( model, model->getBlockIndex( b ) );
		if ( !n )
			continue;
		QPointF hs, ts;
		if ( !worldToScreen( n->worldTrans().translation, hs ) )
			continue;
		float d2 = float( QPointF::dotProduct( pos - hs, pos - hs ) );
		if ( skelOverlayArm.contains( b )
			 && worldToScreen( boneTailIn( b, skelOverlayArmList, skelOverlaySize * 2.0f ), ts ) ) {
			QPointF ab = ts - hs;
			float len2 = float( QPointF::dotProduct( ab, ab ) );
			if ( len2 > 1e-3f ) {
				float t = qBound( 0.0f, float( QPointF::dotProduct( pos - hs, ab ) ) / len2, 1.0f );
				QPointF proj = hs + ab * t;
				d2 = qMin( d2, float( QPointF::dotProduct( pos - proj, pos - proj ) ) );
			}
		}
		if ( d2 < best ) {
			best = d2;
			bestBone = b;
		}
	}
	return bestBone;
}

//! Pose Mode's armature, and the Skeleton Manager's:
//! Everything that is PER-VIEW stays here -- the relationship lines, the depth ramp, the pins, the hover, the
//! selection -- and nothing that is per-view draws a bone.
void GLView::drawPoseSkeleton()
{
	// Also runs for the Skeleton Manager, which wants the same armature drawing
	// without entering Pose Mode (Pose Mode additionally makes bones draggable).
	if ( ( !poseMode && !skeletonView ) || !model || !scene || poseBones.isEmpty() )
		return;

	// Pass 1: thin dashed relationship lines to each bone's parent (Blender's
	// bone relationship lines) — dim, so they read as structure, not clutter.
	if ( poseShowRelations ) {
		glDisable( GL_DEPTH_TEST );
		glDepthMask( GL_FALSE );
		scene->loadModelViewMatrix( viewTransform() );
		scene->setGLLineWidth( 1.0f * float( devicePixelRatioF() ) );
		scene->setGLColor( 0.5f, 0.5f, 0.55f, 0.45f );
		for ( int b : poseBones ) {
			int p = model->getParent( b );
			if ( p < 0 || !poseBones.contains( p ) )
				continue;
			Node * n = scene->getNode( model, model->getBlockIndex( b ) );
			Node * pn = scene->getNode( model, model->getBlockIndex( p ) );
			if ( n && pn )
				scene->drawDashLine( pn->worldTrans().translation, n->worldTrans().translation, 8 );
		}
		glDepthMask( GL_TRUE );
		glEnable( GL_DEPTH_TEST );
	}

	// Depth range across the drawn bones, so nearer bones can be drawn brighter
	// than farther ones — a strong cue that makes a dense cluster far easier to
	// read and pick (nearest = full brightness, farthest = dim).
	const Transform vt = viewTransform();
	float dMin = 1e30f, dMax = -1e30f;
	QHash<int, float> depth;
	for ( int b : poseBones ) {
		Node * n = scene->getNode( model, model->getBlockIndex( b ) );
		if ( !n )
			continue;
		const float d = -( vt * n->worldTrans().translation )[2];   // camera-space, +front
		depth.insert( b, d );
		dMin = qMin( dMin, d );
		dMax = qMax( dMax, d );
	}
	const float dRange = qMax( 1e-3f, dMax - dMin );

	// The bone list, in the terms the shared renderer understands:
	// The KIND is the Skeleton Manager's class, exactly as the Overlays armature reads it, so a deforming bone
	// is the same blue in both views.
	QVector<ArmatureBone> list;
	list.reserve( poseBones.size() );
	for ( int b : poseBones ) {
		Node * n = scene->getNode( model, model->getBlockIndex( b ) );
		if ( !n )
			continue;
		ArmatureBone ab;
		ab.block = b;
		ab.head = n->worldTrans().translation;
		ab.tail = poseBoneTail( b );
		ab.kind = skelOverlayClass.value( b, int( SkelDeforming ) );
		ab.body = true;
		ab.stub = false;
		ab.active = ( b == objActive );
		ab.selected = objSelection.contains( b );
		ab.hovered = ( b == poseHoverBone );
		ab.pinned = posePinned.contains( b );
		ab.fade = ( dMax - depth.value( b, dMax ) ) / dRange;   // 1 near, 0 far
		list.append( ab );
	}

	ArmatureStyle style;
	style.display = armDisplay;
	style.xray = armXray;
	style.lineWidth = 1.8f;
	style.pointSize = 5.0f;
	style.depthFade = true;
	drawArmature( list, style );
}

// Overlays > Show Skeleton:
// His words: "Add to the overlays: View skeleton, shows you the bones, basically the same view as in the
// skeleton manager".

void GLView::setSkeletonOverlay( bool on )
{
	if ( skeletonOverlay == on )
		return;
	skeletonOverlay = on;
	if ( on ) {
		// Always rebuild on the way in: the flag is restored from QSettings during construction, before any
		// file is open, so "it was already on" is not evidence that the list belongs to the model now loaded.
		skelOverlayDirty = true;
		skelOverlayCensus = SkeletonOverlayCensus();
		// ...and build it NOW as well.
		if ( model && scene )
			refreshSkeletonOverlay();
		skelOverlayDirty = true;
	} else {
		skelOverlayBones.clear();
		skelOverlayClass.clear();
		skelOverlayDrawnAt.clear();
		skelOverlayDrawnSegs.clear();
		skelOverlayCensus = SkeletonOverlayCensus();
		skelOverlayHover = -1;
		skelOverlayFiltered = 0;
	}
	update();
}

void GLView::refreshSkeletonOverlay()
{
	skelOverlayDirty = false;
	skelOverlayBones.clear();
	skelOverlayClass.clear();
	skelOverlayMissing = 0;
	skelOverlayFiltered = 0;
	if ( !model || !scene )
		return;

	const SkeletonReport report = skeletonAnalyse( model );

	// THE OVERLAY LISTS EXACTLY WHAT THE SKELETON MANAGER LISTS:
	// bungo, 2026-09-11, verbatim: "for that bone view toggle, shouldn't it mirror the skeleton manager
	// view?".
	const QList<int> listed = skeletonListedBlocks( report, skelOverlayChip,
		skelOverlaySearch, skeletonIsolated );
	const QSet<int> listedSet( listed.begin(), listed.end() );

	for ( const SkeletonBoneInfo & b : report.bones ) {
		if ( b.block < 0 )
			continue;
		if ( !scene->findNode( model, model->getBlockIndex( b.block ) ) ) {
			// The analysis reads the FILE; the overlay draws the SCENE.
			skelOverlayMissing++;
			continue;
		}
		// The class is recorded for EVERY node the file has, not only the drawn
		// ones, because Pose Mode's own bone list is built by a different rule
		// and reads its colours out of this table.
		skelOverlayClass.insert( b.block, b.isNotABone() ? int( SkelNotABone )
			: ( b.isUnusedBone() ? int( SkelUnused ) : int( SkelDeforming ) ) );
		if ( !listedSet.contains( b.block ) ) {
			skelOverlayFiltered++;		// the chip or the search removed this row
			continue;
		}
		skelOverlayBones.append( b.block );
	}
	std::sort( skelOverlayBones.begin(), skelOverlayBones.end() );

	/* THE ARMATURE -- which pairs may be joined by a BODY.
	 *
	 * The first cut of this overlay drew a body between every parent and child
	 * in the list, and at frame 46 of a running clip that produced segments
	 * 300.5 units long fanning out of the character: the clip carries the
	 * travel on the COM track (487 units), while `Root`, `Camera`, `CamTarget`,
	 * `CamTargetParent`, `Camera Control` and the eight `AnimObject*` nodes
	 * stay at the world origin, and each of them was being joined to a relative
	 * that had moved. `CharacterBumper` and `EyeLeftDummy001` did the same from
	 * the file's own root. Measured, all of them, in
	 * scratchpad/skelfix_20260910/segments_frame46.tsv.
	 *
	 * THE RULE, and it is a rule about the FILE, never a list of names: a body
	 * is drawn only between two ARMATURE nodes, where the armature is
	 *
	 *   every node a skin lists (the Skeleton Manager's Bones filter -- its
	 *   Deforming and Unused classes), CLOSED UPWARDS through the parent chain,
	 *   and then CUT at the deepest node that still has every one of those
	 *   bones at or beneath it.
	 *
	 * The upward closure is what keeps the rig intact: FO4 body meshes weight
	 * the `*_skin` helper bones, so `Pelvis`, `LLeg_Thigh`, `LLeg_Calf`,
	 * `LArm_UpperArm`, `COM` and the whole limb chain are NOT in the Bones
	 * filter at all -- taking the filter alone would have cut the skeleton into
	 * 60 disconnected pieces of the 129 it draws (40 with a track test on top).
	 * The cut at the common root is what removes `Root` and the file root above
	 * it, and with them the last long segment (`Root` -> `COM`, 300.5 units).
	 * Camera, weapon, anim-object, bumper and eye-dummy nodes are outside the
	 * armature because no skin bone is beneath them, not because of their names.
	 *
	 * A NODE IS NEVER HIDDEN by this: every row in the list still gets a joint
	 * marker, so the overlay's census still equals the Skeleton Manager's, which
	 * is the harness's gate (a).
	 *
	 * The closure is computed over the WHOLE file, not over the listed rows
	 * . Under the Bones chip the listed rows are the 93 skin bones
	 * and none of the `*_skin` helpers' parents is among them; closing over the
	 * listing alone would cut the rig into 93 pieces, which is the very defect
	 * SKELFIX measured. What the chip decides is which nodes are DRAWN; the
	 * armature stays a fact about the file.
	 */
	skelOverlayArm.clear();
	skelOverlayRule.clear();
	{
		QVector<int> boneRows;
		QSet<int> fileNodes;
		for ( const SkeletonBoneInfo & b : report.bones ) {
			if ( b.block < 0 )
				continue;
			fileNodes.insert( b.block );
			if ( !b.isNotABone() )
				boneRows.append( b.block );
		}
		const QSet<int> shown( skelOverlayBones.begin(), skelOverlayBones.end() );

		if ( boneRows.isEmpty() ) {
			// FALLBACK, named in words (CONSTITUTION rule 10).
			skelOverlayArm = shown;
			skelOverlayRule = tr( "No skin in this file, so there is no bone class to "
				"close over: every one of the %1 drawn nodes is drawn as a bone." ).arg( shown.count() );
		} else {
			// how many of the bones sit at or beneath each block
			QHash<int, int> below;
			for ( int b : boneRows ) {
				int x = b;
				for ( int guard = 0; x >= 0 && guard <= fileNodes.count() + 2; guard++ ) {
					below[x] = below.value( x, 0 ) + 1;
					x = model->getParent( x );
				}
			}
			// the DEEPEST block that still has all of them beneath it
			int common = -1, commonDepth = -1;
			for ( auto it = below.constBegin(); it != below.constEnd(); ++it ) {
				if ( it.value() != boneRows.count() )
					continue;
				int d = 0, x = model->getParent( it.key() );
				for ( ; x >= 0 && d <= fileNodes.count() + 2; d++ )
					x = model->getParent( x );
				if ( d > commonDepth ) {
					commonDepth = d;
					common = it.key();
				}
			}
			for ( int b : skelOverlayBones ) {
				// ONLY A NODE ON SOME BONE'S OWN CHAIN:
				// `below` holds every bone and every ancestor of a bone, and nothing else.
				if ( !below.contains( b ) )
					continue;
				bool inside = false;
				int x = b;
				for ( int guard = 0; x >= 0 && guard <= fileNodes.count() + 2; guard++ ) {
					if ( x == common ) {
						inside = true;
						break;
					}
					x = model->getParent( x );
				}
				if ( inside )
					skelOverlayArm.insert( b );
			}
			const QString rootName = ( common >= 0 )
				? model->get<QString>( model->getBlockIndex( common ), "Name" ) : QString();
			skelOverlayRule = tr( "Bones are drawn between armature nodes only: the %1 node(s) "
				"a skin lists, plus every node between them, rooted at %2. The other %3 drawn node(s) "
				"-- camera, anim-object, weapon, attach and root nodes, which no skin bone sits "
				"beneath -- get a joint marker and no bone.%4" )
				.arg( boneRows.count() )
				.arg( rootName.isEmpty() ? tr( "the file root" ) : rootName )
				.arg( skelOverlayBones.count() - skelOverlayArm.count() )
				.arg( skelOverlayFiltered > 0
					? tr( " The Skeleton Manager's filter is hiding %1 more." ).arg( skelOverlayFiltered )
					: QString() );
		}
		skelOverlayArmList.clear();
		skelOverlayArmList.reserve( skelOverlayArm.count() );
		for ( int b : skelOverlayBones ) {
			if ( skelOverlayArm.contains( b ) )
				skelOverlayArmList.append( b );
		}
	}

	const float s = characteristicBoneSize( skelOverlayBones );
	if ( s > 0.0f )
		skelOverlaySize = s;
}

void GLView::drawSkeletonOverlay()
{
	if ( !skeletonOverlay || !model || !scene )
		return;
	if ( skelOverlayDirty )
		refreshSkeletonOverlay();
	if ( skelOverlayBones.isEmpty() )
		return;

	SkeletonOverlayCensus c;
	c.draws = skelOverlayCensus.draws + 1;
	c.missingNodes = skelOverlayMissing;
	c.filtered = skelOverlayFiltered;
	skelOverlayDrawnAt.clear();
	skelOverlayDrawnAt.reserve( skelOverlayBones.size() );
	skelOverlayDrawnSegs.clear();

	QHash<int, Vector3> head;
	head.reserve( skelOverlayBones.size() );
	for ( int b : skelOverlayBones )
		if ( Node * n = scene->findNode( model, model->getBlockIndex( b ) ) )
			head.insert( b, n->worldTrans().translation );

	// THE BODY'S OTHER END is the nearest DRAWN armature ancestor, not simply the parent.
	auto drawnAncestor = [&]( int b ) {
		int x = model->getParent( b );
		for ( int guard = 0; x >= 0 && guard <= skelOverlayClass.size() + 2; guard++ ) {
			if ( head.contains( x ) && skelOverlayArm.contains( x ) )
				return x;
			x = model->getParent( x );
		}
		return -1;
	};

	// Which ARMATURE bones have a drawn child: a bone with none gets a stub
	// instead of a body.
	QSet<int> hasDrawnChild;
	QHash<int, int> bodyFrom;
	for ( int b : skelOverlayBones ) {
		if ( !skelOverlayArm.contains( b ) || !head.contains( b ) )
			continue;
		const int p = drawnAncestor( b );
		if ( p >= 0 ) {
			bodyFrom.insert( b, p );
			hasDrawnChild.insert( p );
		}
	}

	const float cap = skelOverlaySize * 2.0f;
	QVector<ArmatureBone> list;
	list.reserve( skelOverlayBones.size() );

	auto fill = [&]( int b ) {
		ArmatureBone ab;
		ab.block = b;
		ab.kind = qBound( 0, skelOverlayClass.value( b, 2 ), 2 );
		ab.selected = objSelection.contains( b );
		ab.active = ( b == objActive );
		ab.hovered = ( b == skelOverlayHover );
		return ab;
	};

	// Bodies first, then stubs, then one joint ball per NODE -- the order the
	// overlay has always drawn in, which drawArmature() keeps (the armature is
	// blended with no depth test, so the order decides a crossing pixel).
	for ( int b : skelOverlayBones ) {
		if ( !bodyFrom.contains( b ) )
			continue;
		ArmatureBone ab = fill( b );
		ab.head = head.value( bodyFrom.value( b ) );
		ab.tail = head.value( b );
		ab.body = true;
		ab.stub = false;
		ab.ball = false;
		list.append( ab );
		skelOverlayDrawnSegs.append( qMakePair( ab.head, ab.tail ) );
		c.segments++;
	}
	for ( int b : skelOverlayBones ) {
		if ( !head.contains( b ) )
			continue;
		if ( !skelOverlayArm.contains( b ) || hasDrawnChild.contains( b ) )
			continue;
		// The stub points at the mean of the bone's DRAWN children, so a bone
		// whose only child is outside the armature does not aim at it.
		ArmatureBone ab = fill( b );
		ab.head = head.value( b );
		ab.tail = boneTailIn( b, skelOverlayArmList, cap );
		ab.body = true;
		ab.stub = true;
		ab.ball = false;
		list.append( ab );
		skelOverlayDrawnSegs.append( qMakePair( ab.head, ab.tail ) );
		c.stubs++;
	}
	// EVERY listed node gets its joint ball, armature or not: a node outside the
	// armature is still listed and still visible, it is simply never joined to
	// anything.
	for ( int b : skelOverlayBones ) {
		if ( !head.contains( b ) )
			continue;
		ArmatureBone ab = fill( b );
		ab.head = head.value( b );
		ab.tail = ab.head;
		ab.body = false;
		ab.ball = true;
		list.append( ab );
		skelOverlayDrawnAt.insert( b, ab.head );
		c.nodes++;
		if ( ab.kind == SkelDeforming )
			c.deforming++;
		else if ( ab.kind == SkelUnused )
			c.unused++;
		else
			c.notABone++;
		if ( !skelOverlayArm.contains( b ) )
			c.skipped++;		// a joint marker, and nothing else
	}

	ArmatureStyle style;
	style.display = armDisplay;
	style.xray = armXray;
	style.lineWidth = 1.6f;		// a FIXED pixel width: the same weight at every zoom
	style.pointSize = 5.0f;
	// `Wire` is the exact way back, and the old overlay had no depth ramp --
	// "a colour that also encodes depth cannot also encode a class".
	style.depthFade = ( armDisplay != ArmWire );
	drawArmature( list, style );

	c.bones = c.deforming + c.unused;
	c.names = skelOverlayCensus.names;	// written by the QPainter pass below
	skelOverlayCensus = c;

	// WW_SKELOVERLAY_DUMP=<file>: every drawn node, with the screen position THIS draw put it at.
	WW_SWITCH_STATIC( QString, dumpPath, wwEnvStr( "WW_SKELOVERLAY_DUMP" ) );
	if ( !dumpPath.isEmpty() ) {
		QFile f( dumpPath );
		if ( f.open( QIODevice::WriteOnly | QIODevice::Text ) ) {
			QTextStream ts( &f );
			ts << "# viewport " << width() << "x" << height()
				<< "  chip " << skelOverlayChip << "  search '" << skelOverlaySearch
				<< "'  display " << armDisplay << "  xray " << ( armXray ? 1 : 0 ) << "\n";
			ts << "block\tname\tkind\tmarkerOnly\tscreenX\tscreenY\tworldX\tworldY\tworldZ\n";
			for ( const ArmatureBone & ab : list ) {
				QPointF sp( -1.0, -1.0 );
				worldToScreen( ab.head, sp );
				ts << ab.block << "\t"
					<< model->get<QString>( model->getBlockIndex( ab.block ), "Name" ) << "\t"
					<< ab.kind << "\t" << ( ab.body ? 0 : 1 ) << "\t"
					<< QString::number( sp.x(), 'f', 1 ) << "\t"
					<< QString::number( sp.y(), 'f', 1 ) << "\t"
					<< QString::number( ab.head[0], 'f', 3 ) << "\t"
					<< QString::number( ab.head[1], 'f', 3 ) << "\t"
					<< QString::number( ab.head[2], 'f', 3 ) << "\n";
			}
			ts.flush();
			f.close();
		}
	}
}

//! Bone names for the Overlays armature:
//! bungo's screenshot that started this lane had all 130 node names painted at once over the model, and his
//! word for it was clutter.
void GLView::paintSkeletonOverlayNames( QPainter & painter )
{
	skelOverlayCensus.names = 0;
	if ( !skeletonOverlay || !model || !scene || skelOverlayDrawnAt.isEmpty() )
		return;

	const bool all = ( armNames == 1 ) || scene->hasOption( Scene::ShowNodes );
	QSet<int> want;
	if ( !all ) {
		if ( skelOverlayHover >= 0 )
			want.insert( skelOverlayHover );
		if ( objActive >= 0 )
			want.insert( objActive );
		for ( int s : objSelection )
			want.insert( s );
		if ( want.isEmpty() )
			return;
	}

	painter.setRenderHint( QPainter::Antialiasing, true );
	QFont f = painter.font();
	f.setPointSizeF( 8.0 );
	painter.setFont( f );
	int painted = 0;
	for ( auto it = skelOverlayDrawnAt.constBegin(); it != skelOverlayDrawnAt.constEnd(); ++it ) {
		if ( !all && !want.contains( it.key() ) )
			continue;
		const QString name = model->get<QString>( model->getBlockIndex( it.key() ), "Name" );
		if ( name.isEmpty() )
			continue;
		QPointF sp;
		if ( !worldToScreen( it.value(), sp ) )
			continue;
		const QPointF at = sp + QPointF( 6, 3 );
		painter.setPen( QColor( 0, 0, 0, 200 ) );
		painter.drawText( at + QPointF( 1, 1 ), name );
		// The SAME palette function the bone itself and the dock's row use.
		const int cls = qBound( 0, skelOverlayClass.value( it.key(), 2 ), 2 );
		const int state = ( it.key() == objActive ) ? 2
			: ( objSelection.contains( it.key() ) ? 1
			: ( it.key() == skelOverlayHover ? 3 : 0 ) );
		painter.setPen( skeletonKindColor( cls, state ) );
		painter.drawText( at, name );
		painted++;
	}
	skelOverlayCensus.names = painted;
}

void GLView::setVertexPaintPreviewColors( int targetBlock, const QVector<Color4> & colors )
{
	Shape * shape = shapeForBlock( targetBlock );
	if ( !shape || colors.size() != shape->verts.size() )
		return;
	shape->colors = colors;
	shape->clearHash();
	update();
}

void GLView::setVertexPaintMode( bool enabled, int targetBlock, float radius )
{
	/* Physics Sim is exclusive with every other viewport mode, and the rule
	 * lives here rather than in the mode menu's handlers: two of the six
	 * already forgot it, which left the sim running underneath Pose Mode.
	 */
	if ( enabled && physicsPreview.active() )
		setPhysicsSimMode( false );
	if ( enabled && riggingWeightPaintMode )
		setRiggingWeightPaintMode( false );
	if ( enabled && segmentPaintMode )
		setSegmentPaintMode( false );
	if ( enabled && ( !model || !scene || targetBlock < 0 || !shapeForBlock( targetBlock ) ) )
		enabled = false;
	const bool wasEnabled = vertexPaintMode;

	vertexPaintTarget = enabled ? targetBlock : -1;
	vertexPaintRadius = qBound( 4.0f, radius, 400.0f );
	vertexPaintProjectionValid = false;
	vertexPaintScreen.clear();
	vertexPaintCandidates.clear();

	if ( enabled && !wasEnabled ) {
		if ( editMode )
			setEditMode( false );
		QModelIndex target = model->getBlockIndex( targetBlock );
		scene->currentBlock = target;
		scene->currentIndex = target.sibling( target.row(), 0 );
		setEditMode( true );
		if ( !editMode ) {
			vertexPaintTarget = -1;
			return;
		}
		editShapeBlocks.clear();
		editShapeBlocks.insert( targetBlock );
		editShapeBlock = targetBlock;
		scene->restPoseBlock = targetBlock;
		scene->transformDirty = true;	// rest-pose switch changes worldTrans derivation
		for ( int i = pickedElems.size() - 1; i >= 0; i-- )
			if ( pickedElems.at( i ).shapeBlock != targetBlock )
				pickedElems.remove( i );
		vertexPaintMode = true;
		// Paint on the same evaluated surface the user sees in Object Mode.
		scene->options.setFlag( Scene::DoSkinning, true );
		if ( Shape * shape = shapeForBlock( targetBlock ) )
			shape->updateBoneTransforms();
		refreshPickedElementPositions();
		vertexPaintBrushEnabled = true;
		boxSelecting = boxSelectDrag = false;
		circleSelecting = circlePainting = circleErasing = false;
		vertexPaintPos = QPointF( mapFromGlobal( QCursor::pos() ) );
		setCursor( Qt::BlankCursor );
	} else if ( !enabled && wasEnabled ) {
		if ( vertexPaintStroke )
			emit vertexPaintStrokeEnded( false );
		vertexPaintStroke = false;
		vertexPaintMode = false;
		vertexPaintBrushEnabled = false;
		unsetCursor();
		if ( editMode )
			setEditMode( false );
	}

	if ( wasEnabled != vertexPaintMode ) {
		emit vertexPaintBrushChanged( vertexPaintBrushActive() );
		emit vertexPaintModeChanged( vertexPaintMode );
	}
	if ( vertexPaintMode )
		emit gizmoStatus( vertexPaintBrushEnabled
			? tr( "Vertex Paint - Brush: LMB paints, wheel = zoom, RMB = menu, Tab = Object Mode, Esc = done" )
			: tr( "Vertex Paint - Select: 1/2/3 vertex/edge/face, Tab = brush" ) );
	update();
}

void GLView::setVertexPaintBrushEnabled( bool enabled )
{
	if ( !vertexPaintMode )
		enabled = false;
	if ( vertexPaintBrushEnabled == enabled )
		return;
	if ( vertexPaintStroke )
		emit vertexPaintStrokeEnded( false );
	vertexPaintStroke = false;
	vertexPaintBrushEnabled = enabled;
	vertexPaintProjectionValid = false;
	vertexPaintScreen.clear();
	vertexPaintCandidates.clear();
	if ( enabled ) {
		boxSelecting = boxSelectDrag = false;
		circleSelecting = circlePainting = circleErasing = false;
		vertexPaintPos = QPointF( mapFromGlobal( QCursor::pos() ) );
		setCursor( Qt::BlankCursor );
		emit gizmoStatus( tr( "Vertex Paint - Brush: LMB paints, wheel = zoom, RMB = menu, Tab = Object Mode" ) );
	} else {
		unsetCursor();
		emit gizmoStatus( tr( "Vertex Paint - Select: 1/2/3 vertex/edge/face, Tab = brush" ) );
	}
	emit vertexPaintBrushChanged( enabled );
	update();
}

void GLView::setSegmentPaintMode( bool enabled, int targetBlock, float radius )
{
	/* Physics Sim is exclusive with every other viewport mode, and the rule
	 * lives here rather than in the mode menu's handlers: two of the six
	 * already forgot it, which left the sim running underneath Pose Mode.
	 */
	if ( enabled && physicsPreview.active() )
		setPhysicsSimMode( false );
	if ( enabled && riggingWeightPaintMode ) setRiggingWeightPaintMode( false );
	if ( enabled && vertexPaintMode ) setVertexPaintMode( false );
	if ( enabled && ( !model || !scene || targetBlock < 0 || !shapeForBlock( targetBlock ) ) )
		enabled = false;
	const bool wasEnabled = segmentPaintMode;
	segmentPaintTarget = enabled ? targetBlock : -1;
	segmentPaintRadius = qBound( 4.0f, radius, 400.0f );
	segmentPaintProjectionValid = false;
	segmentPaintScreen.clear();
	segmentPaintCandidates.clear();
	if ( enabled && !wasEnabled ) {
		if ( editMode ) setEditMode( false );
		QModelIndex target = model->getBlockIndex( targetBlock );
		scene->currentBlock = target;
		scene->currentIndex = target.sibling( target.row(), 0 );
		setEditMode( true );
		if ( !editMode ) { segmentPaintTarget = -1; return; }
		editShapeBlocks.clear();
		editShapeBlocks.insert( targetBlock );
		editShapeBlock = targetBlock;
		scene->restPoseBlock = targetBlock;
		scene->transformDirty = true;	// rest-pose switch changes worldTrans derivation
		for ( int i = pickedElems.size() - 1; i >= 0; i-- )
			if ( pickedElems.at( i ).shapeBlock != targetBlock ) pickedElems.remove( i );
		segmentPaintMode = true;
		scene->options.setFlag( Scene::DoSkinning, true );
		if ( Shape * shape = shapeForBlock( targetBlock ) ) shape->updateBoneTransforms();
		refreshPickedElementPositions();
		setPickMode( 3 );
		segmentPaintBrushEnabled = true;
		boxSelecting = boxSelectDrag = false;
		circleSelecting = circlePainting = circleErasing = false;
		segmentPaintPos = QPointF( mapFromGlobal( QCursor::pos() ) );
		setCursor( Qt::BlankCursor );
	} else if ( !enabled && wasEnabled ) {
		if ( segmentPaintStroke ) emit segmentPaintStrokeEnded( false );
		segmentPaintStroke = false;
		segmentPaintMode = false;
		segmentPaintBrushEnabled = false;
		unsetCursor();
		if ( editMode ) setEditMode( false );
	}
	if ( wasEnabled != segmentPaintMode ) {
		emit segmentPaintBrushChanged( segmentPaintBrushActive() );
		emit segmentPaintModeChanged( segmentPaintMode );
	}
	if ( segmentPaintMode )
		emit gizmoStatus( segmentPaintBrushEnabled
			? tr( "Segment Paint - Brush: LMB assigns/removes faces, wheel = zoom, Tab = Object Mode" )
			: tr( "Segment Paint - Face Select: selection masks painting, Tab = brush" ) );
	update();
}

void GLView::setSegmentPaintBrushEnabled( bool enabled )
{
	if ( !segmentPaintMode ) enabled = false;
	if ( segmentPaintBrushEnabled == enabled ) return;
	if ( segmentPaintStroke ) emit segmentPaintStrokeEnded( false );
	segmentPaintStroke = false;
	segmentPaintBrushEnabled = enabled;
	segmentPaintProjectionValid = false;
	segmentPaintScreen.clear();
	segmentPaintCandidates.clear();
	if ( enabled ) {
		boxSelecting = boxSelectDrag = false;
		circleSelecting = circlePainting = circleErasing = false;
		segmentPaintPos = QPointF( mapFromGlobal( QCursor::pos() ) );
		setCursor( Qt::BlankCursor );
	} else {
		unsetCursor();
		setPickMode( 3 );
	}
	emit segmentPaintBrushChanged( enabled );
	emit gizmoStatus( enabled
		? tr( "Segment Paint - Brush: LMB assigns/removes faces, wheel = zoom, Tab = Object Mode" )
		: tr( "Segment Paint - Face Select: selection masks painting, Tab = brush" ) );
	update();
}

void GLView::setRiggingWeightPaintBrushEnabled( bool enabled )
{
	if ( !riggingWeightPaintMode )
		enabled = false;
	if ( riggingWeightPaintBrushEnabled == enabled )
		return;
	if ( riggingWeightPaintStroke )
		emit riggingWeightStrokeEnded( false );
	riggingWeightPaintStroke = false;
	riggingWeightPaintBrushEnabled = enabled;
	riggingWeightPaintProjectionValid = false;
	riggingWeightPaintScreen.clear();
	riggingWeightPaintCandidates.clear();
	if ( enabled ) {
		boxSelecting = boxSelectDrag = false;
		circleSelecting = circlePainting = circleErasing = false;
		riggingWeightPaintPos = QPointF( mapFromGlobal( QCursor::pos() ) );
		setCursor( Qt::BlankCursor );
		emit gizmoStatus( tr( "Weight Paint - Brush: LMB paints, wheel = zoom, Tab = Object Mode, RMB/Esc = done" ) );
	} else {
		unsetCursor();
		emit gizmoStatus( tr( "Weight Paint - Select: 1/2/3 vertex/edge/face, Ctrl+X fills, Tab = brush" ) );
	}
	emit riggingWeightPaintBrushChanged( enabled );
	update();
}

void GLView::fillRiggingWeightSelection()
{
	if ( !riggingWeightPaintMode || riggingWeightPaintTarget < 0 )
		return;
	// One pending fill at a time.
	if ( paintFillPending )
		return;
	QSet<int> selected = pickedVertexRefs().value( riggingWeightPaintTarget );
	if ( selected.isEmpty() ) {
		emit gizmoStatus( tr( "Weight Paint: select vertices, edges, or faces before Ctrl+X" ) );
		return;
	}
	paintFillPending = true;
	// Run outside the key-event handler so the snapshot/undo push and any
	// resulting modal cannot re-enter the event that triggered us.
	QTimer::singleShot( 0, this, [this]() {
		paintFillPending = false;
		if ( !riggingWeightPaintMode || riggingWeightPaintTarget < 0 )
			return;
		QSet<int> sel = pickedVertexRefs().value( riggingWeightPaintTarget );
		if ( sel.isEmpty() )
			return;
		QVector<int> vertices( sel.constBegin(), sel.constEnd() );
		std::sort( vertices.begin(), vertices.end() );
		QVector<float> fullStrength( vertices.size(), 1.0f );
		emit riggingWeightStrokeBegan();
		emit riggingWeightBrushSample( riggingWeightPaintTarget, vertices, fullStrength,
			2, riggingWeightPaintWeight, 1.0f ); // Replace at the current Weight value
		emit riggingWeightStrokeEnded( true );
	} );
}

void GLView::fillSegmentPaintSelection()
{
	if ( !segmentPaintMode || segmentPaintTarget < 0 )
		return;
	if ( paintFillPending )
		return;
	Shape * shape = shapeForBlock( segmentPaintTarget );
	if ( !shape ) return;
	paintFillPending = true;
	QTimer::singleShot( 0, this, [this]() {
		paintFillPending = false;
		if ( !segmentPaintMode || segmentPaintTarget < 0 )
			return;
		Shape * shape = shapeForBlock( segmentPaintTarget );
		if ( !shape ) return;
		QSet<int> exactFaces;
		QSet<int> selectedVertices = pickedVertexRefs().value( segmentPaintTarget );
		for ( const auto & pe : pickedElems )
			if ( pe.shapeBlock == segmentPaintTarget && pe.type == 3 && pe.e0 >= 0 )
				exactFaces.insert( pe.e0 );
		QSet<int> selectedFaces = exactFaces;
		if ( exactFaces.isEmpty() && !selectedVertices.isEmpty() ) {
			for ( int triangle = 0; triangle < shape->triangles.size(); triangle++ ) {
				const Triangle & tri = shape->triangles.at( triangle );
				if ( selectedVertices.contains( tri.v1() ) || selectedVertices.contains( tri.v2() )
					|| selectedVertices.contains( tri.v3() ) ) selectedFaces.insert( triangle );
			}
		}
		if ( selectedFaces.isEmpty() ) {
			emit gizmoStatus( tr( "Segment Paint: select vertices, edges, or faces before Ctrl+X" ) );
			return;
		}
		QVector<int> triangles = selectedFaces.values();
		std::sort( triangles.begin(), triangles.end() );
		emit segmentPaintStrokeBegan();
		emit segmentPaintBrushSample( segmentPaintTarget, triangles );
		emit segmentPaintStrokeEnded( true );
	} );
}

float	GLView::Settings::vertexPointSize = 5.0f;
float	GLView::Settings::tbnPointSize = 7.0f;
float	GLView::Settings::vertexSelectPointSize = 8.5f;
float	GLView::Settings::vertexPointSizeSelected = 10.0f;
float	GLView::Settings::lineWidthAxes = 2.0f;
float	GLView::Settings::lineWidthWireframe = 1.6f;
float	GLView::Settings::lineWidthHighlight = 2.5f;
float	GLView::Settings::lineWidthGrid = 1.4f;
float	GLView::Settings::lineWidthSelect = 5.0f;
float	GLView::Settings::zoomInScale = 0.95f;
float	GLView::Settings::zoomOutScale = 1.0f / 0.95f;

static int & wwPureSettingsGen()
{
	static int gen = 1;
	return gen;
}

void GLView::updateSettings()
{
	wwPureSettingsGen()++;
	QSettings settings;
	settings.beginGroup( "Settings/Render" );

	// Default follows the skin ("viewport") rather than a neutral 46/46/46 grey,
	// which read cold next to the blue-charcoal chrome. A bake that clears
	// to its own colours holds the lock (see wwLockBackground).
	if ( !wwLockBackground )
		cfg.background = Color4( settings.value( "Colors/Background",
			QColor::fromString( wwSkinColor( "viewport" ) ) ).value<QColor>() );

	// Same-name .pbrm discovery. Cached into a static so material resolution
	// never reads QSettings per shader property. Direct .pbrm links are not
	// affected by this toggle.
	setPbrmAutoReplace( settings.value( "PBRM Auto Replace", true ).toBool() );
	// Preserve the Settings defaults on a clean profile.
	cfg.fov = std::clamp( settings.value( "General/Camera/Field Of View", 60.0f ).toFloat(), 45.0f, 120.0f );
	cfg.moveSpd = std::clamp( settings.value( "General/Camera/Movement Speed", 350.0f ).toFloat(), 0.0f, 7000.0f );
	cfg.rotSpd = std::clamp( settings.value( "General/Camera/Rotation Speed", 45.0f ).toFloat(), 15.0f, 1500.0f );
	cfg.upAxis = UpAxis(settings.value( "General/Up Axis", ZAxis ).toInt());
	// User Perspective is the DEFAULT now, index 6 — Blender's startup view.
	if ( !settings.value( "General/Camera/Startup Direction Moved To User", false ).toBool() ) {
		if ( settings.value( "General/Camera/Startup Direction", 6 ).toInt() == 1 )
			settings.setValue( "General/Camera/Startup Direction", 6 );
		settings.setValue( "General/Camera/Startup Direction Moved To User", true );
	}
	int	z = settings.value( "General/Camera/Startup Direction", 6 ).toInt();
	static const ViewState	startupDirections[7] = {
		ViewLeft, ViewFront, ViewTop, ViewRight, ViewBack, ViewBottom, ViewUser
	};
	cfg.startupDirection = startupDirections[std::clamp< int >( z, 0, 6 )];
	z = settings.value( "General/Camera/Mwheel Zoom Speed", 8 ).toInt();
	z = std::clamp< int >( z, 0, 16 );

	// viewport display sizes (Options > Settings > Render > Viewport Display)
	gizmoSizeMul = settings.value( "General/Gizmo Cursor Size", 1.75 ).toFloat();
	wireWidthMul = settings.value( "General/Wireframe Thickness", 1.0 ).toFloat();
	vertexPointSize = settings.value( "General/Edit Vertex Size", 5.0 ).toFloat();
	selLineWidth = settings.value( "General/Selection Line Width", 2.0 ).toFloat();

	settings.endGroup();

	if ( scene )
		scene->updateSettings( settings );

	// TODO: make these configurable via the UI
	double	p = devicePixelRatioF();
	Settings::vertexPointSize = float( p * 5.0 );
	Settings::tbnPointSize = float( p * 7.0 );
	Settings::vertexSelectPointSize = float( p * 8.5 );
	Settings::vertexPointSizeSelected = float( p * 10.0 );
	Settings::lineWidthAxes = float( p * 2.0 );
	Settings::lineWidthWireframe = float( p * 1.6 );
	Settings::lineWidthHighlight = float( p * 2.5 );
	Settings::lineWidthGrid = float( p * 1.4 );
	Settings::lineWidthSelect = float( p * 5.0 );

	double	tmp = std::pow( 0.95, std::sqrt( double(1 << z) * (1.0 / 256.0) ) );
	Settings::zoomInScale = float( tmp );
	Settings::zoomOutScale = float( 1.0 / tmp );
}

void GLView::update3D()
{
	updateSettings();
	if ( !vkPureMode && glCtx && isValid() ) {
		auto	prvContext = pushGLContext();
		glClearColor( cfg.background.red(), cfg.background.green(), cfg.background.blue(), cfg.background.alpha() );
		popGLContext( prvContext );
	}
	update();
}

static bool envMapFileListFilterFunction( void * p, const std::string_view & s )
{
	(void) p;
	if ( !s.starts_with("textures/") )
		return false;
	if ( !(s.ends_with(".dds") || s.ends_with(".hdr")) )
		return false;
	return ( s.find("/cubemaps/") != std::string_view::npos );
}

bool GLView::selectPBRCubeMapForGame( quint32 bsVersion )
{
	if ( bsVersion < 151 )
		return false;
	bool	isStarfield = ( bsVersion >= 170 );
	Game::GameMode	game = ( !isStarfield ? Game::FALLOUT_76 : Game::STARFIELD );
	QString	cfgPath( !isStarfield ? "Settings/Render/General/Cube Map Path FO 76" : "Settings/Render/General/Cube Map Path STF" );

	std::set< std::string_view >	fileSet;
	Game::GameManager::list_files( fileSet, game, &envMapFileListFilterFunction );
	QSettings	settings;
	std::string	prvPath( settings.value( cfgPath ).toString().toStdString() );
	if ( !prvPath.empty() && fileSet.find( prvPath ) == fileSet.end() )
		prvPath.clear();

	FileBrowserWidget	fileBrowser( 640, 480, "Select Default Environment Map", fileSet, prvPath,
										&( Game::GameManager::getGameResources( game ) ) );
	const std::string_view *	newPath = nullptr;
	if ( fileBrowser.exec() == QDialog::Accepted )
		newPath = fileBrowser.getItemSelected();
	if ( !newPath || newPath->empty() )
		return false;

	if ( NifSkope::getOptions() )
		NifSkope::getOptions()->apply();
	settings.setValue( cfgPath, QString::fromLatin1( newPath->data(), qsizetype(newPath->length()) ) );
	if ( NifSkope::getOptions() )
		emit NifSkope::getOptions()->loadSettings();

	return true;
}

void GLView::selectPBRCubeMap()
{
	if ( model && selectPBRCubeMapForGame( model->getBSVersion() ) ) {
		if ( scene ) {
			if ( scene->renderer )
				scene->renderer->updateSettings();
			updateScene();
		}
	}
}

Color4 GLView::clearColor() const
{
	return cfg.background;
}

void GLView::setBackground( const Color4 & c )
{
	cfg.background = c;
	if ( !vkPureMode && isValid() ) {
		auto prvContext = pushGLContext();
		glClearColor( c.red(), c.green(), c.blue(), c.alpha() );
		popGLContext( prvContext );
	}
}


/*
 * Scene
 */

Scene * GLView::getScene()
{
	return scene;
}

void GLView::updateScene()
{
	scene->update( model, QModelIndex() );
	update();
}

void GLView::setAnimationEnabled( bool on )
{
	if ( on )
		animState |= AnimEnabled;
	else
		animState &= ~AnimEnabled;
	if ( scene )
		scene->animate = on;
	lastTime = std::chrono::steady_clock::now();
	update();
}

void GLView::updateAnimationState( bool checked )
{
	QAction * action = qobject_cast<QAction *>(sender());
	if ( action ) {
		auto opt = AnimationState( action->data().toInt() );

		if ( checked )
			animState |= opt;
		else
			animState &= ~opt;

		if ( opt == AnimPlay && checked && scene && scene->timeMax() > scene->timeMin() ) {
			const bool reverse = ( animSpeed * animDir < 0.0f );
			if ( reverse ? ( time <= scene->timeMin() + 1e-4f ) : ( time >= scene->timeMax() - 1e-4f ) ) {
				time = reverse ? scene->timeMax() : scene->timeMin();
				emit sceneTimeChanged( time, scene->timeMin(), scene->timeMax() );
			}
		}

		scene->animate = (animState & AnimEnabled);
		lastTime = std::chrono::steady_clock::now();

		update();
	}
}


/*
 *  OpenGL
 */

void wwStartupMark( const char * stage );	// main.cpp (lane STARTSPEED1)

void GLView::initializeGL()
{
	auto	cx = context();
	// Obtain a functions object and resolve all entry points
	auto	glFuncs = cx->functions();
	if ( !glFuncs ) {
		QMessageBox::critical( nullptr, "NifSkope error", tr( "Could not obtain OpenGL functions" ) );
		std::exit( 1 );
	}
	glFuncs->initializeOpenGLFunctions();
	scene->setOpenGLContext( cx );
	glContext = scene->renderer;
	textures->setOpenGLContext( glContext );
	wwStartupMark( "gl context" );
	updateShaders();		// should be called after TexCache is initialized
	wwStartupMark( "shaders" );
	glClearColor( cfg.background.red(), cfg.background.green(), cfg.background.blue(), cfg.background.alpha() );

	// Initial viewport values
	//	Made viewport and aspect member variables.
	//	They were being updated every single frame instead of only when resizing.
	//glGetIntegerv( GL_VIEWPORT, viewport );
	aspect = (GLdouble)width() / (GLdouble)height();

	GLenum err;

	// Check for errors
	while ( ( err = glGetError() ) != GL_NO_ERROR )
		qDebug() << tr( "glview.cpp - GL ERROR (init) : " ) << getGLErrorString( int(err) );
}

void GLView::updateShaders()
{
	if ( vkPureMode || !glCtx || !isValid() )
		return;
	auto	prvContext = pushGLContext();
	scene->updateShaders();
	popGLContext( prvContext );
	update();
}

static Matrix4 wwComputePureProjection( Scene * scene, float axis, float sc, bool persp, double fovDeg,
	double zoom, float dist, double aspect, bool applyJitter = false )
{
	BoundSphere bs = scene ? ( scene->view * scene->bounds() ) : BoundSphere();
	if ( scene && scene->hasOption( Scene::ShowAxes ) )
		bs |= BoundSphere( scene->view * Vector3(), axis );
	const float bounds = std::max<float>( bs.radius, 1024.0f * sc );
	GLdouble nr = std::fabs( bs.center[2] ) - bounds * 1.5;
	GLdouble fr = std::fabs( bs.center[2] ) + bounds * 1.5;
	const double asp = ( aspect > 1.0e-6 ) ? aspect : 1.0;
	Matrix4 P;
	if ( persp ) {
		if ( nr > fr )
			std::swap( nr, fr );
		nr = std::max<GLdouble>( nr, sc );
		fr = std::max<GLdouble>( fr, nr + sc );
		if ( scene && scene->nifModel && wwCellLightsFor( scene->nifModel ) ) {
			const GLdouble raw = fr;
			fr = std::ceil( fr / 8192.0 ) * 8192.0;
			static GLdouble said = -1.0;
			if ( fr != said ) {
				said = fr;
				qInfo().noquote() << QStringLiteral( "cell projection: far %1 (bounds gave %2)" ).arg( fr, 0, 'f', 0 ).arg( raw, 0, 'f', 1 );
			}
		}
		if ( scene ) {
			if ( const float farReach = wwCellFarLodReach( scene ); farReach > 0.0f ) {
				const Vector3 o = scene->view * wwCellFarLodOrigin( scene );
				fr = std::max<GLdouble>( fr, GLdouble( o.length() ) + GLdouble( farReach ) * 1.05 );
				fr = std::max<GLdouble>( fr, GLdouble( wwEndlessSeaReach( scene ) ) * 1.05 );
				nr = wwCellFarLodNear( nr );
				nr = wwCellFarLodNearCap( scene, nr, std::tan( fovDeg / 360.0 * M_PI ), asp );
				fr = std::max<GLdouble>( fr, nr + sc );
				wwCellFarLodPlanes( nr, fr );
			}
		}
		const GLdouble h2 = std::tan( fovDeg / 360.0 * M_PI ) * nr;
		const GLdouble w2 = h2 * asp;
		P = Matrix4::fromFrustum( -w2, +w2, -h2, +h2, nr, fr );
		// Reverse-Z [0,1] depth: -nr -> 1.0, -fr -> 0.0 (P(2,3) = -1.0f from fromFrustum)
		P( 2, 2 ) = float( nr / ( fr - nr ) );
		P( 3, 2 ) = float( ( nr * fr ) / ( fr - nr ) );
		cellSurfaceNotePlanes( nr, fr, true );
	} else {
		const GLdouble h2 = dist / std::max( zoom, 1.0e-6 );
		const GLdouble w2 = h2 * asp;
		P = Matrix4::fromOrtho( -w2, +w2, -h2, +h2, nr, fr );
		// Reverse-Z [0,1] depth: -nr -> 1.0, -fr -> 0.0
		const GLdouble dz = ( std::fabs( fr - nr ) > 1.0e-9 ) ? ( fr - nr ) : 1.0;
		P( 2, 2 ) = float( 1.0 / dz );
		P( 3, 2 ) = float( fr / dz );
		cellSurfaceNotePlanes( nr, fr, false );
	}
	if ( applyJitter && scene )
		wwGameTaaJitterProjection( scene, P );
	if ( scene )
		scene->setPureProjection( P );
	return P;
}

void GLView::glProjection( [[maybe_unused]] int x, [[maybe_unused]] int y )
{
	if ( !scene->haveRenderer() )
		return;

	BoundSphere bs = scene->view * scene->bounds();

	if ( scene->hasOption(Scene::ShowAxes) ) {
		bs |= BoundSphere( scene->view * Vector3(), axis );
	}

	float bounds = std::max< float >( bs.radius, 1024.0f * scale() );


	GLdouble nr = std::fabs( bs.center[2] ) - bounds * 1.5;
	GLdouble fr = std::fabs( bs.center[2] ) + bounds * 1.5;

	if ( perspectiveMode || (view == ViewWalk) || wwPathActive ) {
		// Perspective View
		if ( nr > fr ) {
			// add: swap them when needed
			std::swap( nr, fr );
		}
		nr = std::max< GLdouble >( nr, scale() );
		// ensure distance
		fr = std::max< GLdouble >( fr, nr + scale() );
		// a cell's far plane in whole steps of 8192 units, so a node whose bounds wobble (Memory Den: two
		// far planes 72 units apart inside one launch) no longer moves the depth of every frame
		if ( wwCellLightsFor( scene->nifModel ) ) {
			const GLdouble raw = fr;
			fr = std::ceil( fr / 8192.0 ) * 8192.0;
			static GLdouble said = -1.0;
			if ( fr != said ) {
				said = fr;
				qInfo().noquote() << QStringLiteral( "cell projection: far %1 (bounds gave %2)" ).arg( fr, 0, 'f', 0 ).arg( raw, 0, 'f', 1 );
			}
		}
		// the far field is outside the bounds; the far plane reaches it, the near plane
		// rises to the game's own order (fNearDistance 15) so the depth holds 250000 units. 0 = no far field.
		if ( const float farReach = wwCellFarLodReach( scene ); farReach > 0.0f ) {
			const Vector3 o = scene->view * wwCellFarLodOrigin( scene );	// the reach is measured from the far centre
			fr = std::max< GLdouble >( fr, GLdouble( o.length() ) + GLdouble( farReach ) * 1.05 );
			fr = std::max< GLdouble >( fr, GLdouble( wwEndlessSeaReach( scene ) ) * 1.05 );	// lane FARSEA1: the sea's rim
			nr = wwCellFarLodNear( nr );
			nr = wwCellFarLodNearCap( scene, nr, std::tan( ( wwPathActive ? GLdouble( wwPathFov ) : GLdouble( cfg.fov / Zoom ) )
				/ 360 * M_PI ), aspect );	// lane PERFLOAD1: never past the far land
			fr = std::max< GLdouble >( fr, nr + scale() );
			wwCellFarLodPlanes( nr, fr );	// the near gate reads these
		}

		// the path camera's own fov
		const GLdouble fovDeg = wwPathActive ? GLdouble( wwPathFov ) : GLdouble( cfg.fov / Zoom );
		GLdouble h2 = std::tan( fovDeg / 360 * M_PI ) * nr;
		GLdouble w2 = h2 * aspect;
		Matrix4 P = Matrix4::fromFrustum( -w2, +w2, -h2, +h2, nr, fr );
		cellSurfaceNotePlanes( nr, fr, true );	// the depth probe's planes
		wwGameTaaJitterProjection( scene, P );	// inert unless the TAA row is on and paintGL armed it
		scene->renderer->setProjectionMatrix( P );
	} else {
		// Orthographic View
		GLdouble h2 = Dist / Zoom;
		GLdouble w2 = h2 * aspect;
		Matrix4 P = Matrix4::fromOrtho( -w2, +w2, -h2, +h2, nr, fr );
		cellSurfaceNotePlanes( nr, fr, false );
		wwGameTaaJitterProjection( scene, P );
		scene->renderer->setProjectionMatrix( P );
	}
}


//! How many frames the viewport has painted, and how long in them.
static quint64 wwPaintCounter = 0;
static qint64 wwPaintNanos = 0;
quint64 wwGlPaintCount() { return wwPaintCounter; }
//! lane EMPTY240 R12-1: one step per resizeGL (valid context or not): the TAA jitter's kept viewport is asked again
static quint64 wwResizeGen = 0;
quint64 wwGlResizeGen() { return wwResizeGen; }
qint64 wwGlPaintNanos() { return wwPaintNanos; }

// the imagespace's measure (src/gl/celllights.h).
static void wwCellImageSpaceMeasurePass( Scene * scene )
{
	if ( !wwCellImageSpaceWanted( scene ) || !scene->renderer )
		return;
	auto fn = scene->renderer->fn;
	WW_SWITCH_STATIC( QString, dump, QString::fromLocal8Bit( wwEnv( "WW_CELL_IS_DUMP" ) ) );
	GLint prevFbo = 0, vp[4] = { 0, 0, 0, 0 };
	glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &prevFbo );
	glGetIntegerv( GL_VIEWPORT, vp );
	const int div = dump.isEmpty() ? 4 : 1;
	const int w = std::max( 1, vp[2] / div ), h = std::max( 1, vp[3] / div );
	static std::unique_ptr<QOpenGLFramebufferObject> fbo;
	if ( !fbo || fbo->width() != w || fbo->height() != h ) {
		QOpenGLFramebufferObjectFormat fmt;
		fmt.setInternalTextureFormat( GL_RGBA32F );
		fmt.setAttachment( QOpenGLFramebufferObject::Attachment::CombinedDepthStencil );
		fbo = std::make_unique<QOpenGLFramebufferObject>( w, h, fmt );
	}
	if ( !fbo->isValid() )
		return;
	GLfloat prevClear[4];
	glGetFloatv( GL_COLOR_CLEAR_VALUE, prevClear );
	fbo->bind();
	glViewport( 0, 0, w, h );
	glClearColor( 0.0f, 0.0f, 0.0f, 0.0f );
	glClear( GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT );
	glDisable( GL_BLEND );
	wwCellImageSpaceMeasuring( true );
	scene->draw();
	wwCellImageSpaceMeasuring( false );
	glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );	// the renderer masked every non-cell-lit draw
	glDepthMask( GL_TRUE );
	glDisable( GL_STENCIL_TEST );
	std::vector<float> px( size_t( w ) * size_t( h ) * 4 );
	// the stencil (renderer.cpp): bit 0 a cell-lit fragment landed, bit 1 the last one was blended/not cell-lit
	std::vector<unsigned char> cover( size_t( w ) * size_t( h ) );
	QElapsedTimer wwReadClock;	// lane EMPTY240 R4-2: a same-frame read-back (only when the linear frame could not measure)
	wwReadClock.start();
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, fbo->handle() );
	glPixelStorei( GL_PACK_ALIGNMENT, 4 );
	glReadPixels( 0, 0, w, h, GL_RGBA, GL_FLOAT, px.data() );
	glPixelStorei( GL_PACK_ALIGNMENT, 1 );
	glReadPixels( 0, 0, w, h, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, cover.data() );
	WwSync::add( WwSync::ReadPixels, double( wwReadClock.nsecsElapsed() ) );
	glPixelStorei( GL_PACK_ALIGNMENT, 4 );
	fn->glBindFramebuffer( GL_FRAMEBUFFER, GLuint( prevFbo ) );
	glViewport( vp[0], vp[1], vp[2], vp[3] );
	glClearColor( prevClear[0], prevClear[1], prevClear[2], prevClear[3] );
	// the mean over the pixels a cell-lit fragment reached: the void around a model is not in the game's frame
	const double wgt[3] = { 0.2125, 0.7154, 0.0721 };
	double sum = 0.0;
	int counted = 0;
	for ( size_t i = 0; i < cover.size(); i++ ) {
		if ( !( cover[i] & 1 ) )
			continue;
		counted++;
		for ( int c = 0; c < 3; c++ )
			if ( std::isfinite( px[i * 4 + c] ) )
				sum += wgt[c] * px[i * 4 + c];
	}
	// lane PHYSUNITS1 (RESUME 11-09 b): the seed takes the physical camera's meter too (one law, wwPhysMeter)
	const float physMeter = wwPhysMeter( px.data(), int( cover.size() ), cover.data() );
	wwCellImageSpaceSetAdapted( scene, wwAtmoAdapted( physMeter >= 0.0f ? physMeter : float( sum / double( std::max( counted, 1 ) ) ), counted,
		int( cover.size() ) ), counted );
	// the game blooms a quarter-size copy of the HDR; a full-size (dump) measure is averaged 4x4
	wwCellImageSpaceSetBloom( scene, px.data(), w, h, div == 1 ? 4 : 1 );
	WW_SWITCH_STATIC( bool, echo, wwEnvInt( "WW_IS_MEASURE_ECHO" ) == 1 );	// set against the frame's
	static QString said;
	if ( echo && wwCellImageSpaceEcho( scene ) != said ) {
		said = wwCellImageSpaceEcho( scene );
		qInfo().noquote() << "cell is measure (pass):" << said;
	}
	if ( !dump.isEmpty() ) {
		QFile f( dump );
		if ( f.open( QIODevice::WriteOnly ) ) {
			const qint32 hd[2] = { w, h };
			f.write( reinterpret_cast<const char *>( hd ), sizeof( hd ) );
			f.write( reinterpret_cast<const char *>( px.data() ), qint64( px.size() * sizeof( float ) ) );
			f.write( reinterpret_cast<const char *>( cover.data() ), qint64( cover.size() ) );
		}
		QFile t( dump + QStringLiteral( ".txt" ) );
		if ( t.open( QIODevice::WriteOnly | QIODevice::Text ) )
			QTextStream( &t ) << wwCellImageSpaceEcho( scene ) << "\n";
	}
}

namespace
{
constexpr const char * kFpsKey = "Settings/Render/View/Show Framerate";
struct WwFpsMeter
{
	bool init = false, on = false;
	QElapsedTimer win;
	int frames = 0;
	double cpuMs = 0.0;
	QString line;
	// lane MODULES1 item 7: the GPU's own frame time, GL_TIMESTAMP pairs read 4 frames late (no stall)
	double gpuMs = 0.0;
	int gpuN = 0;
	GLuint q[4][2] = {};
	bool pending[4] = {};
	bool qMade = false, qOk = false;
	int slot = 0;
};
WwFpsMeter & wwFps()
{
	static WwFpsMeter m;
	if ( !m.init ) {
		m.init = true;
		m.on = QSettings().value( QLatin1StringView( kFpsKey ), false ).toBool();
	}
	return m;
}
}	// namespace

bool wwFramerateOverlayOn()
{
	return wwFps().on;
}

/* lane MODULES1 item 7 (bungo 11-09: the CPU ms of ~200 included the GPU wait): mark 0 at the paint's start, mark 1
 * before the 2D overlays; the pair from 4 paints ago is read only when its result is there. Red
 * WW_FPS_GPU_RED=1: no GPU figure, as before. */
static void wwFpsGpuMark( int which )
{
	WwFpsMeter & m = wwFps();
	WW_SWITCH_STATIC( bool, gpuRed, wwEnvInt( "WW_FPS_GPU_RED" ) == 1 );
	QOpenGLContext * c = QOpenGLContext::currentContext();
	if ( !m.on || gpuRed || !c )
		return;
	using QueryCounterFn = void ( QOPENGLF_APIENTRYP )( GLuint, GLenum );
	using QueryU64Fn = void ( QOPENGLF_APIENTRYP )( GLuint, GLenum, GLuint64 * );
	static QueryCounterFn qc = nullptr;
	static QueryU64Fn qu = nullptr;
	QOpenGLExtraFunctions * xf = c->extraFunctions();
	if ( !m.qMade ) {
		m.qMade = true;
		qc = reinterpret_cast<QueryCounterFn>( c->getProcAddress( "glQueryCounter" ) );
		qu = reinterpret_cast<QueryU64Fn>( c->getProcAddress( "glGetQueryObjectui64v" ) );
		m.qOk = qc && qu && xf;
		if ( m.qOk )
			xf->glGenQueries( 8, &m.q[0][0] );
	}
	if ( !m.qOk )
		return;
	constexpr GLenum kTimestamp = 0x8E28;	// GL_TIMESTAMP
	constexpr GLenum kAvailable = 0x8867;	// GL_QUERY_RESULT_AVAILABLE
	const int s = m.slot;
	if ( which == 0 ) {
		if ( m.pending[s] ) {
			GLuint avail = 0;
			xf->glGetQueryObjectuiv( m.q[s][1], kAvailable, &avail );
			if ( avail ) {
				GLuint64 t0 = 0, t1 = 0;
				qu( m.q[s][0], GL_QUERY_RESULT, &t0 );
				qu( m.q[s][1], GL_QUERY_RESULT, &t1 );
				if ( t1 > t0 ) {
					m.gpuMs += double( t1 - t0 ) * 1.0e-6;
					m.gpuN++;
				}
			}
			m.pending[s] = false;
		}
		qc( m.q[s][0], kTimestamp );
		m.pending[s] = false;
	} else {
		qc( m.q[s][1], kTimestamp );
		m.pending[s] = true;
		m.slot = ( s + 1 ) % 4;
	}
}

void wwSetFramerateOverlay( bool on )
{
	WwFpsMeter & m = wwFps();
	m.on = on;
	m.frames = 0;
	m.cpuMs = 0.0;
	m.line.clear();
	m.win.invalidate();
	QSettings().setValue( QLatin1StringView( kFpsKey ), on );
}

/* lane EMPTY240 ITEM 0: the frame pacer (framepacer.h). The rows are read from QSettings once, then held here. */
namespace
{
struct WwPacingRows
{
	bool init = false;
	bool vsync = false;
	int cap = 0;
};
WwPacingRows & wwPacingRows()
{
	static WwPacingRows r;
	if ( !r.init ) {
		r.init = true;
		QSettings s;
		r.vsync = s.value( QStringLiteral( "GLView/Display/VSync" ), false ).toBool();
		r.cap = s.value( QStringLiteral( "GLView/Display/FrameCap" ), 0 ).toInt();
	}
	return r;
}

bool wwFrameTimerRed()
{
	return wwEnvInt( "WW_FRAMETIMER_RED" ) == 1;
}

struct WwPacer
{
	bool queued = false;
	int cap = 0;	// Hz, 0 = off
	int interval = -1;	// the swap interval set on the view's context (-1 = not yet)
	bool swapOk = true;
	WwFramePacer::Clock clock;
	QString said;	// the last pacing line's facts
	double saidAt = -10.0;
	// R3-0b: request to paint, the `frame request:` line every 5 s
	double requestAt = -1.0, reqSum = 0.0, reqMax = 0.0, reqWinAt = -1.0;
	int reqN = 0;
	// R5-3: a paint sent by the tick asks for the next one here; the frames started straight from the last / by a post
	bool inTick = false, wantNext = false;
	int straight = 0, posted = 0;
	// R6-2: the view's 6 ms gears timer, stopped while the pacer drives frames; R6-3: ticks that sent a paint, requests dropped
	QPointer<QTimer> gearsTimer;
	bool gearsLooked = false, gearsRed = false, gearsStopped = false;
	int gearsSaid = 0, ticks = 0, dropped = 0;
	int straightPosted = 0;	// R7-3: straight frames that left only posted messages / due timers to the loop
};
WwPacer & wwPacer()
{
	static WwPacer p;
	return p;
}

//! the pacing and frame-wall clock (QueryPerformanceCounter; processSeconds() steps with the system tick)
double wwPaceNowS()
{
	static QElapsedTimer t;
	if ( !t.isValid() )
		t.start();
	return double( t.nsecsElapsed() ) * 1e-9;
}

//! lane EMPTY240 item 1: this paint's marks and the second's sums (framepacer.h WwFrameWall)
struct WwWall
{
	WwFrameWall::Marks cur;
	WwFrameWall::Window win;
	bool connected = false;
};
WwWall & wwWall()
{
	static WwWall w;
	return w;
}

//! adds the scope's seconds to one named part of this paint
struct WwWallPart
{
	double & part;
	const double t0;
	explicit WwWallPart( double & p ) : part( p ), t0( wwPaceNowS() ) {}
	~WwWallPart()
	{
		const double d = wwPaceNowS() - t0;
		part += d;
		PassTime::gapNamed( d );	// lane VKFRAME1 build 88: named, so out of the gaps' other-in-frame
	}
};

/* lane VKFRAME1 build 91: other-in-frame's frame-start (the pass timers' frame start to the first pass, the wall's
 * named transform left out) by step, summed over the frame wall's window: a clock read at each step's end */
struct WwStartSteps
{
	static constexpr int Count = 5;
	double ms[Count] = {};
	double last = -1.0;
	// lane EMPTY240 R12-1: "camera and uniforms" by call
	static constexpr int CamCount = 7;
	double cam[CamCount] = {};
	double camLast = -1.0;
};
WwStartSteps & wwStartSteps()
{
	static WwStartSteps s;
	return s;
}
void wwStartStepBegin()
{
	wwStartSteps().last = wwStartSteps().camLast = wwPaceNowS();
}
//! lane EMPTY240 R12-1: the end of one call inside "camera and uniforms" (a clock read)
void wwCamStepMark( int step )
{
	WwStartSteps & s = wwStartSteps();
	const double now = wwPaceNowS();
	if ( s.camLast >= 0.0 )
		s.cam[step] += ( now - s.camLast ) * 1e3;
	s.camLast = now;
}
void wwStartStepEnd( int step )
{
	WwStartSteps & s = wwStartSteps();
	const double now = wwPaceNowS();
	if ( s.last >= 0.0 )
		s.ms[step] += ( now - s.last ) * 1e3;
	s.last = now;
}
QByteArray wwStartStepsTake( double frames )
{
	static const char * const names[WwStartSteps::Count] = { "texture params", "clear, compile, centre", "camera and uniforms",
		"cell cull frame", "cell lights" };
	WwStartSteps & s = wwStartSteps();
	QByteArray out = " | frame-start by step =";
	for ( int i = 0; i < WwStartSteps::Count; i++ )
		out += QByteArray( i ? " + " : " " ) + names[i] + " " + QByteArray::number( frames > 0.0 ? s.ms[i] / frames : 0.0, 'f', 3 );
	static const char * const camNames[WwStartSteps::CamCount] = { "cam dump", "shadow view", "debug view", "projection",
		"view and light", "global uniforms", "vertex attribs" };
	out += " | camera and uniforms by call (EMPTY240 R12-1) =";
	for ( int i = 0; i < WwStartSteps::CamCount; i++ )
		out += QByteArray( i ? " + " : " " ) + camNames[i] + " " + QByteArray::number( frames > 0.0 ? s.cam[i] / frames : 0.0, 'f', 3 );
	s = WwStartSteps();
	return out;
}

/* lane EMPTY240 R10-5: build 84's spikes after the goto sat in gaps outside the GPU zones (frame 296: 647 ms CPU after
 * the texture pump; frame 402: 1264 ms CPU after the sun cascades). A drawing-thread step over 50 ms prints its name;
 * a clock read each end, no GL, at most 32 lines. */
struct WwSlowStep
{
	const char * name;
	const double t0;
	explicit WwSlowStep( const char * n ) : name( n ), t0( wwPaceNowS() ) {}
	~WwSlowStep()
	{
		const double ms = ( wwPaceNowS() - t0 ) * 1e3;
		static int said = 0;
		if ( ms < 50.0 || said >= 32 )
			return;
		said++;
		std::fprintf( stderr, "frame slow step: %s %.1f ms CPU in paint %llu (EMPTY240 R10-5: a drawing-thread step "
			"outside the GPU zones over 50 ms)\n", name, ms, static_cast<unsigned long long>( wwPaintCounter ) );
	}
};
}	// namespace

bool wwVsyncOn()
{
	if ( wwEnvIsSet( "WW_VSYNC" ) )
		return wwEnvInt( "WW_VSYNC" ) != 0;
	if ( wwFrameTimerRed() )
		return true;	// build 71
	return wwPacingRows().vsync;
}

void wwSetVsync( bool on )
{
	wwPacingRows().vsync = on;
	QSettings().setValue( QStringLiteral( "GLView/Display/VSync" ), on );
}

int wwFrameCapRow()
{
	if ( wwEnvIsSet( "WW_FRAME_CAP" ) ) {
		const QString v = wwEnvStr( "WW_FRAME_CAP" ).trimmed();
		return v.compare( QLatin1String( "refresh" ), Qt::CaseInsensitive ) == 0 ? -1 : v.toInt();
	}
	return wwPacingRows().cap;
}

void wwSetFrameCap( int row )
{
	wwPacingRows().cap = row;
	QSettings().setValue( QStringLiteral( "GLView/Display/FrameCap" ), row );
}

/* At the paint's start: the cap's clock, the swap interval when the row changed, and the pacing line on a change.
 * `wants` = this view wants the next frame (a cell view with a live clock, a playing animation, a held key). */
static void wwPacerFrameStart( GLView * v, bool wants, bool cellView )
{
	WwPacer & p = wwPacer();
	const bool red = wwFrameTimerRed();
	const double refresh = v->screen() ? v->screen()->refreshRate() : 0.0;
	const int row = wwFrameCapRow();
	p.cap = red ? 0 : WwFramePacer::capHz( row, refresh );
	const double now = wwPaceNowS();
	WwFramePacer::started( p.clock, p.cap, now );
	if ( p.requestAt >= 0.0 ) {
		const double ms = ( now - p.requestAt ) * 1e3;
		p.requestAt = -1.0;
		p.reqSum += ms;
		p.reqMax = std::max( p.reqMax, ms );
		p.reqN++;
	}
	if ( p.reqWinAt < 0.0 )
		p.reqWinAt = now;
	if ( now - p.reqWinAt >= 5.0 && p.reqN > 0 ) {
		std::fprintf( stderr, "frame request: the paint starts %.2f ms after the frame's request (mean of %d, longest %.2f), "
			"delivered %s; %d frames started straight after the last one's swap (the message queue empty), %d through the "
			"event loop (red WW_PACERLOOP_RED=1: every frame through the loop, build 77); %d paints for %d pacer ticks, %d ticks "
			"dropped the requests left posted (red WW_PAINTONCE_RED=1: a tick's posted request painted the frame again, build 78); "
			"%d straight frames left only posted messages or due timers to the loop, at most 3 frames (red WW_STRAIGHTPOST_RED=1: "
			"any posted message, Qt's own wake too, sends the frame through the loop, build 80)\n",
			p.reqSum / double( p.reqN ), p.reqN,
			p.reqMax, wwEnvInt( "WW_PAINTDIRECT_RED" ) == 1
				? "by Qt's update timer (WW_PAINTDIRECT_RED=1: QWindow::requestUpdate, 5 ms + the timer's rounding)"
				: "at once (the update request sent by the pacer, Qt's timer not waited for)", p.straight, p.posted,
			p.reqN, p.ticks, p.dropped, p.straightPosted );
		p.reqWinAt = now;
		p.reqSum = p.reqMax = 0.0;
		p.reqN = 0;
		p.straight = p.posted = 0;
		p.ticks = p.dropped = 0;
		p.straightPosted = 0;
	}
	const int interval = ( DEBUG_FRAME_TIME || !wwVsyncOn() ) ? 0 : 1;
	if ( interval != p.interval ) {
		using SwapFn = int ( QOPENGLF_APIENTRYP )( int );	// wglSwapIntervalEXT
		QOpenGLContext * c = QOpenGLContext::currentContext();
		const auto swap = c ? reinterpret_cast<SwapFn>( c->getProcAddress( "wglSwapIntervalEXT" ) ) : nullptr;
		p.swapOk = swap && swap( interval ) != 0;
		p.interval = interval;
	}
	const QString driver = red ? QStringLiteral( "the 6 ms timer (WW_FRAMETIMER_RED=1)" )
		: wants ? ( cellView && wwEnvInt( "WW_FRAMETIMER_RED" ) != 2
			? QStringLiteral( "frames (a cell view draws continuously, each starts when the last is done)" )
			: QStringLiteral( "frames (each starts when the last is done)" ) )
		: cellView ? QStringLiteral( "the 6 ms timer (WW_FRAMETIMER_RED=2: a cell view with its clock stopped)" )
		: QStringLiteral( "the 6 ms timer (an editing view, nothing moves)" );
	const QString cap = p.cap <= 0 ? QStringLiteral( "off" )
		: row < 0 ? QStringLiteral( "%1 fps (monitor refresh)" ).arg( p.cap ) : QStringLiteral( "%1 fps" ).arg( p.cap );
	const QString facts = driver + cap + QString::number( interval ) + QString::number( int( p.swapOk ) );
	if ( facts != p.said && now - p.saidAt >= 1.0 ) {
		p.said = facts;
		p.saidAt = now;
		const double res = wwTimerResolutionMs();
		std::fprintf( stderr, "frame pacing: driven by %s, cap %s, vsync %s%s, timer resolution %s\n", qPrintable( driver ),
			qPrintable( cap ), interval ? "on" : "off", p.swapOk ? "" : " (wglSwapIntervalEXT refused: the driver's own setting)",
			res > 0.0 ? qPrintable( QStringLiteral( "%1 ms" ).arg( res, 0, 'f', 2 ) ) : "unknown" );
	}
}

static void wwPacerTick( GLView * v );

/* lane EMPTY240 R6-2: build 78's between-paints held "Timer to QTimer" 1.6 times a frame at load: the view's own 6 ms
 * timer (GLView ctor, 1000 / FPS) runs advanceGears (cell stream step, physics, animation) beside the pacer's tick, which
 * already runs it once a frame. While the pacer drives frames the timer is stopped; it starts again when the view stops
 * wanting frames (an editing view, nothing moves). Red WW_GEARSTIMER_RED=1: the timer always runs, build 78. */
static void wwGearsTimer( GLView * v, bool pacerDrives )
{
	WwPacer & p = wwPacer();
	if ( !p.gearsLooked ) {
		p.gearsLooked = true;
		p.gearsRed = wwEnvInt( "WW_GEARSTIMER_RED" ) == 1;
		for ( QTimer * t : v->findChildren<QTimer *>( Qt::FindDirectChildrenOnly ) )
			if ( !t->isSingleShot() && t->interval() == 1000 / FPS )
				p.gearsTimer = t;
	}
	QTimer * t = p.gearsTimer.data();
	const bool stop = pacerDrives && !p.gearsRed;
	if ( !t || stop == p.gearsStopped )
		return;
	p.gearsStopped = stop;
	if ( stop )
		t->stop();
	else
		t->start();
	if ( p.gearsSaid < 4 || p.gearsSaid % 100 == 0 )
		std::fprintf( stderr, "frame gears: the view's %d ms gears timer %s (change %d; red WW_GEARSTIMER_RED=1: it runs beside "
			"the pacer, build 78)\n", t->interval(), stop ? "stopped, the pacer's tick steps the gears once a frame"
			: "running, the pacer is idle", p.gearsSaid + 1 );
	p.gearsSaid++;
}

//! at the paint's end (every return): queue the next frame when the view wants one
static void wwPacerAfterPaint( GLView * v, bool wants )
{
	WwPacer & p = wwPacer();
	wwGearsTimer( v, wants && !wwFrameTimerRed() );
	if ( !wants || p.queued || wwFrameTimerRed() )
		return;
	if ( p.inTick ) {
		p.wantNext = true;	// lane EMPTY240 R5-3: the tick that sent this paint goes on (or posts) after the swap
		return;
	}
	p.queued = true;
	p.posted++;
	QTimer::singleShot( 0, v, [v]() { wwPacerTick( v ); } );
}

/*! the queued frame: wait out the cap (short sleeps, then re-posts so input still runs), then a tick and a paint.
 * lane EMPTY240 R5-3: build 77 spent 1.47 ms a frame between the swap and the next paint going round the event loop for
 * the posted tick. A paint this tick sent asks for the next one here instead: with the thread's message queue empty
 * (no input, timer, paint, posted or sent message waits) the next frame starts straight away, up to 4 frames before
 * the loop gets a turn; anything waiting: posted as before. Red WW_PACERLOOP_RED=1: every frame through the loop. */
static void wwPacerTick( GLView * v )
{
	WwPacer & p = wwPacer();
	p.queued = false;
	const bool loopRed = wwEnvInt( "WW_PACERLOOP_RED" ) == 1;
	for ( int run = 0;; run++ ) {
		const double wait = WwFramePacer::waitSeconds( p.clock, p.cap, wwPaceNowS() );
		if ( wait > 0.0 ) {
			{
				WwWallPart wallPart( wwWall().cur.capWait );
				wwPreciseSleep( WwFramePacer::sleepSeconds( wait ) );
			}
			p.queued = true;
			QTimer::singleShot( 0, v, [v]() { wwPacerTick( v ); } );
			return;
		}
		{
			WwWallPart wallPart( wwWall().cur.gears );	// lane EMPTY240 R4-2: named out of between-paints
			QMetaObject::invokeMethod( v, "advanceGears", Qt::DirectConnection );
		}
		p.requestAt = wwPaceNowS();
		v->update();
		/* lane EMPTY240 R3-0b (build 74: 9 ms between paints of a 4 ms frame): update() asks QWindow::requestUpdate, whose
		 * UpdateRequest comes from the platform's update timer (5 ms + the timer's rounding). The pacer sends it now; the
		 * timer's own request later finds nothing dirty. Red WW_PAINTDIRECT_RED=1: wait for Qt's timer. */
		if ( wwEnvInt( "WW_PAINTDIRECT_RED" ) != 1 && v->isExposed() ) {
			QEvent ev( QEvent::UpdateRequest );
			p.inTick = !loopRed;
			p.wantNext = false;
			QCoreApplication::sendEvent( v, &ev );
			p.inTick = false;
			p.ticks++;
			/* lane EMPTY240 R6-3: update() above (and advanceGears' own update calls) posted an UpdateRequest at high
			 * priority; the paint just sent cleared updatePending, so that post stayed in the queue: the message queue was
			 * never empty (build 78: 0 straight frames) and it painted the same frame again with no gears step (849 paints
			 * for ~425 ticks). When the pacer paints next anyway (asked or queued), the leftover requests go. Red
			 * WW_PAINTONCE_RED=1: they stay, build 78. */
			if ( ( p.wantNext || p.queued ) && wwEnvInt( "WW_PAINTONCE_RED" ) != 1 ) {
				QCoreApplication::removePostedEvents( v, QEvent::UpdateRequest );
				p.dropped++;
			}
		}
		if ( !p.wantNext )
			return;	// no paint asked for the next frame here (or it posted it itself)
		p.wantNext = false;
		/* lane EMPTY240 R7-3: build 80 started 0 frames straight (622 through the loop): every tick's update() posts an
		 * UpdateRequest, and the post leaves Qt's wake message in the queue after R6-3 drops the request, so the queue
		 * was never empty. Posted messages and due timers now wait for the loop's turn (at most 3 straight frames); input,
		 * a paint or a sent message still sends the frame through the loop. Red WW_STRAIGHTPOST_RED=1: any posted
		 * message too, build 80. */
		if ( run < 3 && !p.queued ) {
			const int waits = WwBetween::queueWaits();
			if ( waits == 0 || ( waits == 1 && wwEnvInt( "WW_STRAIGHTPOST_RED" ) != 1 ) ) {
				p.straightPosted += waits;
				p.straight++;
				continue;
			}
		}
		p.queued = true;
		p.posted++;
		QTimer::singleShot( 0, v, [v]() { wwPacerTick( v ); } );
		return;
	}
}

/* lane EMPTY240 item 1: at a paint's start the last paint is closed (its wall = start to start); with the pass timers
 * on, the second's line: every part named, and how much of the wall the pass timers hold. */
static void wwWallStart( GLView * v )
{
	WwWall & w = wwWall();
	if ( !w.connected ) {
		w.connected = true;
		QObject::connect( v, &GLView::frameSwapped, v, []() {
			wwWall().cur.swapAt = wwPaceNowS();
			WwBetween::swapped();	// lane EMPTY240 R5-3
		} );
	}
	const double now = wwPaceNowS();
	if ( w.cur.start >= 0.0 && w.cur.finish >= w.cur.start ) {	// lane EMPTY240 R4-2: the paint's CPU time, to the swap's return
		const bool swapped = w.cur.swapAt >= w.cur.finish && w.cur.swapAt <= now;
		WwSync::cpuFrame( ( ( swapped ? w.cur.swapAt : w.cur.finish ) - w.cur.start ) * 1.0e3,
			swapped ? ( w.cur.swapAt - w.cur.finish ) * 1.0e3 : 0.0 );
	}
	WwFrameWall::add( w.win, w.cur, now );
	w.cur = WwFrameWall::Marks();
	w.cur.start = now;
	if ( w.win.frames > 0 && now - w.win.t0 >= 1.0 ) {
		if ( PassTime::on() && w.win.wall > 0.0 ) {
			const double n = double( w.win.frames ), ms = 1e3 / n;
			QByteArray line = QByteArray( "frame wall: " ) + QByteArray::number( w.win.wall * ms, 'f', 2 ) + " ms a frame ("
				+ QByteArray::number( n / w.win.wall, 'f', 1 ) + " fps, " + QByteArray::number( w.win.frames ) + " frames) =";
			for ( int p = 0; p < WwFrameWall::PartCount; p++ )
				line += QByteArray( p ? " + " : " " ) + WwFrameWall::partName( p ) + " "
					+ QByteArray::number( w.win.part[p] * ms, 'f', 2 );
			line += QByteArray( " | the pass timers hold " )
				+ QByteArray::number( 100.0 * w.win.part[WwFrameWall::Passes] / w.win.wall, 'f', 0 ) + " %"
				+ PassTime::otherInFrameTake()	// lane VKFRAME1 build 88
				+ wwStartStepsTake( n );	// lane VKFRAME1 build 91
			std::fprintf( stderr, "%s\n", line.constData() );
		}
		w.win = WwFrameWall::Window();
		wwStartSteps() = WwStartSteps();
	}
}

/* lane EMPTY240 R2-3 (build 72: a GPU reset, TDR, at the first goto; the cascade rebuilds of the jump ran 105-548 ms
 * while the uncapped pacer queued 64-160 ms cell frames): two jobs per frame, always on.
 * 1. The frames-in-flight cap: each paint's end sets a fence, the next paint but one waits on it (1 s at most), so the
 *    driver never holds more than WwFramePacer::framesInFlight frames of GL work. Red WW_FRAMEQUEUE_RED=1: no cap.
 * 2. Each paint's GPU time (GL_TIMESTAMP at its start and end, read only once available: no stall). A camera jump
 *    opens a 240-frame window; when it closes, `frame gpu longest:` names the longest frame (a frame's GPU time bounds
 *    every GL job in it; the Vulkan steps have their own gpu ms on the rtddgi lines). Any frame over 250 ms says so. */
namespace
{
struct WwGpuFrames
{
	static constexpr int kSlots = 8;
	bool made = false, ok = false;
	GLuint q[kSlots][2] = {};
	quint64 frameOf[kSlots] = {};
	bool pending[kSlots] = {};
	bool begun = false;
	int slot = 0;
	GLsync fence[4] = {};
	int capSaid = -1;
	int waits = 0, timeouts = 0;
	double waitLongestMs = 0.0, jumpU = 0.0;
	WwFramePacer::GpuLongest win;
	Vector3 lastPos;
	bool havePos = false;
	// LATE ITEM 5: the `hardware use:` window (5 s)
	QElapsedTimer hwWin, paintT;
	double hwGpuMs = 0.0, hwPaintMs = 0.0, hwWorkers = 0.0, hwOwn = 0.0;	// hwOwn: EMPTY240 R3-1, the stream pool
	double hwKind[WwHw::BusyKinds] = {};	// EMPTY240 R5-4: hwOwn by what the workers do
	int hwFrames = 0;
};
WwGpuFrames & wwGpuFrames()
{
	static WwGpuFrames g;
	return g;
}
using WwQueryCounterFn = void ( QOPENGLF_APIENTRYP )( GLuint, GLenum );
using WwQueryU64Fn = void ( QOPENGLF_APIENTRYP )( GLuint, GLenum, GLuint64 * );
WwQueryCounterFn wwGpuQc = nullptr;
WwQueryU64Fn wwGpuQu = nullptr;
}	// namespace

static void wwGpuFrameBegin( const Vector3 & pos )
{
	WwGpuFrames & g = wwGpuFrames();
	QOpenGLContext * c = QOpenGLContext::currentContext();
	QOpenGLExtraFunctions * xf = c ? c->extraFunctions() : nullptr;
	if ( !xf )
		return;
	if ( !g.made ) {
		g.made = true;
		wwGpuQc = reinterpret_cast<WwQueryCounterFn>( c->getProcAddress( "glQueryCounter" ) );
		wwGpuQu = reinterpret_cast<WwQueryU64Fn>( c->getProcAddress( "glGetQueryObjectui64v" ) );
		g.ok = wwGpuQc && wwGpuQu;
		if ( g.ok )
			xf->glGenQueries( 2 * WwGpuFrames::kSlots, &g.q[0][0] );
	}
	const quint64 frame = wwPaintCounter;
	// 1. the cap (re-read each paint: a live set takes the next frame)
	const int cap = WwFramePacer::framesInFlight( wwEnvInt( "WW_FRAMEQUEUE_RED" ) );
	if ( cap != g.capSaid ) {
		g.capSaid = cap;
		std::fprintf( stderr, "frame queue: %s\n", cap > 0
			? QByteArray( "at most " ).append( QByteArray::number( cap ) )
				.append( " frames queued ahead of the GPU (each paint waits on the fence of the paint 2 back, 1 s at most; red WW_FRAMEQUEUE_RED=1: no cap)" ).constData()
			: "no cap (WW_FRAMEQUEUE_RED=1: the driver queues as many frames as it likes, build 72)" );
	}
	for ( int i = 0; i < 4; i++ ) {
		const bool mine = cap > 0 && i == int( frame % quint64( cap ) );
		if ( !g.fence[i] || ( cap > 0 && !mine ) )
			continue;
		if ( mine ) {
			QElapsedTimer t;
			t.start();
			const GLenum r = xf->glClientWaitSync( g.fence[i], 0x00000001 /* GL_SYNC_FLUSH_COMMANDS_BIT */, 1000000000ull );
			const double ms = double( t.nsecsElapsed() ) * 1.0e-6;
			WwSync::add( WwSync::CapFence, ms * 1.0e6 );	// lane EMPTY240 R4-2
			if ( r == 0x911B /* GL_TIMEOUT_EXPIRED */ ) {
				g.timeouts++;
				std::fprintf( stderr, "frame queue: the paint 2 back still runs on the GPU after 1 s (frame %llu): going on\n",
					(unsigned long long)frame );
			}
			if ( ms > 0.05 ) {
				g.waits++;
				g.waitLongestMs = std::max( g.waitLongestMs, ms );
			}
		}
		xf->glDeleteSync( g.fence[i] );
		g.fence[i] = nullptr;
	}
	// 2. a jump opens the window
	if ( g.havePos ) {
		const double dx = double( pos[0] ) - double( g.lastPos[0] );
		const double dy = double( pos[1] ) - double( g.lastPos[1] );
		const double dz = double( pos[2] ) - double( g.lastPos[2] );
		if ( WwFramePacer::GpuLongest::jumped( dx, dy, dz, 4096.0 ) ) {
			if ( g.win.left <= 0 ) {
				g.waits = 0;
				g.timeouts = 0;
				g.waitLongestMs = 0.0;
			}
			g.jumpU = std::sqrt( dx * dx + dy * dy + dz * dz );
			g.win.open( (long long)frame, 240 );
		}
	}
	g.lastPos = pos;
	g.havePos = true;
	g.paintT.start();
	PassTime::gpuWatchFrame( true, frame );	// lane EMPTY240 R3-0: the GPU zones of this paint
	if ( !g.ok )
		return;
	constexpr GLenum kTimestamp = 0x8E28;	// GL_TIMESTAMP
	constexpr GLenum kAvailable = 0x8867;	// GL_QUERY_RESULT_AVAILABLE
	for ( int s = 0; s < WwGpuFrames::kSlots; s++ ) {
		if ( !g.pending[s] )
			continue;
		GLuint avail = 0;
		xf->glGetQueryObjectuiv( g.q[s][1], kAvailable, &avail );
		if ( !avail )
			continue;
		g.pending[s] = false;
		GLuint64 t0 = 0, t1 = 0;
		wwGpuQu( g.q[s][0], GL_QUERY_RESULT, &t0 );
		wwGpuQu( g.q[s][1], GL_QUERY_RESULT, &t1 );
		if ( t1 <= t0 )
			continue;
		const double ms = double( t1 - t0 ) * 1.0e-6;
		g.hwGpuMs += ms;
		WwSync::gpuFrame( ms );	// lane EMPTY240 R4-2
		if ( ms > 250.0 )
			std::fprintf( stderr, "frame gpu long: frame %llu took %.1f ms on the GPU (a reset comes at 2000)\n",
				(unsigned long long)g.frameOf[s], ms );
		if ( g.win.add( (long long)g.frameOf[s], ms ) )
			std::fprintf( stderr, "frame gpu longest: %.1f ms at frame %lld, of the %d frames after a camera jump of %.0f u "
				"(from frame %lld, mean %.1f ms a frame); frames queued ahead of the GPU: %s, the cap waited %d times, "
				"longest %.1f ms, %d waits over 1 s (a frame's GPU time bounds every GL job in it; the Vulkan steps: the rtddgi lines)\n",
				g.win.longestMs, g.win.longestAt, g.win.frames, g.jumpU, g.win.from, g.win.sumMs / double( std::max( 1, g.win.frames ) ),
				cap > 0 ? "capped at 2" : "no cap (WW_FRAMEQUEUE_RED=1)", g.waits, g.waitLongestMs, g.timeouts );
	}
	// this paint's start, in a free slot (one still in flight after 8 paints: this paint goes untimed)
	g.begun = false;
	g.slot = int( frame % quint64( WwGpuFrames::kSlots ) );
	if ( !g.pending[g.slot] ) {
		wwGpuQc( g.q[g.slot][0], kTimestamp );
		g.begun = true;
	}
}

static void wwGpuFrameFinish()
{
	WwGpuFrames & g = wwGpuFrames();
	QOpenGLContext * c = QOpenGLContext::currentContext();
	QOpenGLExtraFunctions * xf = c ? c->extraFunctions() : nullptr;
	if ( !xf )
		return;
	PassTime::gpuWatchFrame( false, wwPaintCounter );
	if ( g.ok && g.begun ) {
		wwGpuQc( g.q[g.slot][1], 0x8E28 );
		g.pending[g.slot] = true;
		g.frameOf[g.slot] = wwPaintCounter;
		g.begun = false;
	}
	if ( g.capSaid > 0 ) {
		const int i = int( wwPaintCounter % quint64( g.capSaid ) );
		if ( g.fence[i] )
			xf->glDeleteSync( g.fence[i] );
		g.fence[i] = xf->glFenceSync( 0x9117 /* GL_SYNC_GPU_COMMANDS_COMPLETE */, 0 );
	}
	/* LATE ITEM 5 (bungo 11-12: "fully utilized, just as if a game would"): one line each 5 s of painting. GPU busy = the
	 * GL frames' GPU time over the wall (the Vulkan traces overlap on the same queue and are not in it); draw thread =
	 * the paints' CPU time over the wall; workers = Qt's pool, mean active / size; the cache = the GPU geometry cache. */
	if ( g.paintT.isValid() ) {
		g.hwPaintMs += double( g.paintT.nsecsElapsed() ) * 1.0e-6;
		g.paintT.invalidate();
	}
	const QThreadPool * pool = QThreadPool::globalInstance();
	g.hwWorkers += double( pool->activeThreadCount() );
	g.hwOwn += double( WwHw::busyCount().load( std::memory_order_relaxed ) );
	for ( int k = 0; k < WwHw::BusyKinds; k++ )
		g.hwKind[k] += double( WwHw::busyKind( k ).load( std::memory_order_relaxed ) );
	g.hwFrames++;
	if ( !g.hwWin.isValid() ) {
		g.hwWin.start();
		g.hwGpuMs = g.hwPaintMs = g.hwWorkers = g.hwOwn = 0.0;
		std::fill( g.hwKind, g.hwKind + WwHw::BusyKinds, 0.0 );
		g.hwFrames = 0;
		return;
	}
	const double wallMs = double( g.hwWin.nsecsElapsed() ) * 1.0e-6;
	if ( wallMs < 5000.0 )
		return;
	const PassTime::CacheCounts & cc = PassTime::cacheCounts();
	// EMPTY240 round 3: the stream pool (R3-1), the RAM cache (R3-3) and the archive opens (R3-2)
	const WwHw::Cache rc = WwHw::cache();
	std::uint64_t arOpens = 0, arShared = 0;
	std::size_t arLive = 0;
	WwHw::archiveOpens( &arOpens, &arShared, &arLive );
	const double fr = double( std::max( 1, g.hwFrames ) );
	std::fprintf( stderr, "hardware use: GPU busy %.0f %% (GL frames' GPU time over the wall), draw thread busy %.0f %%, "
		"workers busy %.1f / %d (stream pool: the one cell builder %.2f, model parse %.2f, texture read-ahead %.2f, archive "
		"trim %.2f, other %.2f) + %.1f / %d (Qt's pool), %.1f fps; RAM cache %lld / %lld MB (%lld files, %lld hits, %lld misses, %lld evicted%s), archives opened %llu "
		"(%llu shared a live mapping, %zu mapped now), GPU geometry cache %lld / %lld MB; "
		"%s\n",
		std::min( 100.0, 100.0 * g.hwGpuMs / wallMs ), std::min( 100.0, 100.0 * g.hwPaintMs / wallMs ),
		g.hwOwn / fr, WwHw::poolSlots(), g.hwKind[WwHw::BusyBuilder] / fr, g.hwKind[WwHw::BusyModels] / fr,
		g.hwKind[WwHw::BusyTextures] / fr, g.hwKind[WwHw::BusyTrim] / fr, g.hwKind[WwHw::BusyOther] / fr, g.hwWorkers / fr, pool->maxThreadCount(), 1000.0 * double( g.hwFrames ) / wallMs,
		(long long)( rc.bytes >> 20 ), (long long)( rc.budget >> 20 ), (long long) rc.files, (long long) rc.hits,
		(long long) rc.misses, (long long) rc.evicted, rc.on ? "" : "; off: WW_RAMCACHE_RED=1",
		(unsigned long long) arOpens, (unsigned long long) arShared, arLive,
		(long long)( cc.usedBytes >> 20 ), (long long)( cc.maxBytes >> 20 ),
		qPrintable( rtddgiAsyncUse( g.hwFrames ) + wwVkFrameUse( g.hwFrames, g.hwGpuMs, wallMs ) ) );
	/* EMPTY240 R3-4: the draws' program routes in the same window. A cell-lit draw that asks the bindless twin sets only
	 * its row (the twin is the per-draw program cache); one that does not runs the whole setupProgram walk. */
	std::int64_t rt[WwHw::RouteCount];
	WwHw::routeTake( rt );
	std::fprintf( stderr, "near draws: %.0f program setups a frame: %.0f cell-lit, %.0f asked the bindless twin, %.0f drawn "
		"bindless, %.0f PBR material, %.0f water; bindless row %s, multi-draw %s; depth prepass: %s\n",
		double( rt[WwHw::RouteCalls] ) / fr, double( rt[WwHw::RouteCell] ) / fr, double( rt[WwHw::RouteAsked] ) / fr,
		double( rt[WwHw::RouteBindless] ) / fr, double( rt[WwHw::RoutePbrm] ) / fr, double( rt[WwHw::RouteWater] ) / fr,
		WwBl::on() ? "on" : "off (the look is off or the context lacks the extensions)", WwBl::mdiOn() ? "on" : "off",
		wwCellAoPrepassEcho().toUtf8().constData() );
	std::fprintf( stderr, "near draws not asking the twin, a frame: %.0f no lighting shader, %.0f bindless off, %.0f far ring "
		"(WW_CELL_FARINST_BL off), %.0f not FO4, %.0f selecting, %.0f refraction, %.0f census; %.0f asked but the twin was "
		"missing (EMPTY240 R4-3)\n",
		double( rt[WwHw::RouteNoLsp] ) / fr, double( rt[WwHw::RouteBlOff] ) / fr, double( rt[WwHw::RouteFarRing] ) / fr,
		double( rt[WwHw::RouteVersion] ) / fr, double( rt[WwHw::RouteSelecting] ) / fr,
		double( rt[WwHw::RouteRefraction] ) / fr, double( rt[WwHw::RouteCensus] ) / fr,
		double( rt[WwHw::RouteTwinMissing] ) / fr );
	WwSync::line( wallMs, g.hwFrames );	// lane EMPTY240 R4-2: CPU, GPU and the waits beside the wall
	g.hwWin.start();
	g.hwGpuMs = g.hwPaintMs = g.hwWorkers = g.hwOwn = 0.0;
	std::fill( g.hwKind, g.hwKind + WwHw::BusyKinds, 0.0 );
	g.hwFrames = 0;
}

/* Wave 317q: the view's notes and tool overlays, one implementation for both paint routes. The Vulkan route's HUD
 * drew only the fps pill, the 3D cursor, the navigation gizmo and the crosshair, so box select, circle select, the
 * knife, loop cut, the paint brushes, the snap marker, Frame Timers, the PRTP labels, the physics HUD, bone names and
 * the mod-pick note never reached the screen there. */
bool GLView::hudToolsActive() const
{
	return ( snapIndicator && ( gizmoMode != 0 || elemTransform ) ) || boxSelectDrag || circleSelecting || knifeActive
		|| loopCutActive || riggingWeightPaintMode || vertexPaintMode || segmentPaintMode || physicsPreview.active()
		|| poseMode || skeletonView;
}

void GLView::paintHudNotes( QPainter & painter, const std::vector<WwCellVolumeLabel> & volLabels, const QString & modPickNote,
	const QStringList & passTimeLines )
{
	if ( !volLabels.empty() ) {	// each room's name (and its group) and each threshold's two rooms
		painter.setRenderHint( QPainter::TextAntialiasing, true );
		QFont f = painter.font();
		const qreal base = f.pointSizeF() > 0 ? f.pointSizeF() : 9.0;
		// labels no longer pile up. Nearest first; a label that meets one already drawn moves one
		// line down, then one line up; if both meet, the farther label is hidden. WW_CELL_VOLUMES_LABELRED=1 (read
		// each frame): every label at its anchor, the old overlap.
		const bool labelRed = qEnvironmentVariableIntValue( "WW_CELL_VOLUMES_LABELRED" ) != 0;
		struct Placed { const WwCellVolumeLabel * l; QPointF sp; float depth; };
		std::vector<Placed> order;
		const Transform vt = viewTransform();
		for ( const WwCellVolumeLabel & l : volLabels ) {
			QPointF sp;
			if ( !worldToScreen( l.at, sp ) )
				continue;
			order.push_back( { &l, sp, -( vt * l.at )[2] } );
		}
		if ( !labelRed )
			std::stable_sort( order.begin(), order.end(), []( const Placed & a, const Placed & b ) { return a.depth < b.depth; } );
		std::vector<QRectF> taken;
		for ( const Placed & p : order ) {
			const WwCellVolumeLabel & l = *p.l;
			f.setPointSizeF( l.isThreshold ? base * 0.85 : base * 1.1 );
			f.setBold( !l.isThreshold );
			painter.setFont( f );
			const QFontMetrics fm( f );
			QPointF at( p.sp.x() - fm.horizontalAdvance( l.text ) * 0.5, p.sp.y() + fm.ascent() * 0.5 );
			if ( !labelRed ) {
				const qreal lh = fm.height() + 1;
				bool placed = false;
				for ( qreal dy : { 0.0, lh, -lh } ) {
					const QRectF box( at.x() - 1, at.y() + dy - fm.ascent() - 1, fm.horizontalAdvance( l.text ) + 3, lh + 1 );
					bool hit = false;
					for ( const QRectF & t : taken )
						if ( t.intersects( box ) ) {
							hit = true;
							break;
						}
					if ( !hit ) {
						taken.push_back( box );
						at.ry() += dy;
						placed = true;
						break;
					}
				}
				if ( !placed )
					continue;
			}
			painter.setPen( QColor( 0, 0, 0, 220 ) );
			painter.drawText( at + QPointF( 1, 1 ), l.text );
			painter.setPen( QColor::fromRgbF( l.rgb[0], l.rgb[1], l.rgb[2] ) );
			painter.drawText( at, l.text );
		}
		f.setBold( false );
		f.setPointSizeF( base );
		painter.setFont( f );
	}
	if ( !passTimeLines.isEmpty() ) {	// top right, one pass a line (CPU / GPU ms)
		QFont f = painter.font();
		f.setPointSizeF( 8.5 );
		painter.setFont( f );
		const QFontMetrics fm( f );
		int y = 18;
		for ( const QString & l : passTimeLines ) {
			const qreal x = qreal( width() ) - fm.horizontalAdvance( l ) - 10.0;
			painter.setPen( QColor( 0, 0, 0, 200 ) );
			painter.drawText( QPointF( x + 1, y + 1 ), l );
			painter.setPen( QColor( 210, 220, 240 ) );
			painter.drawText( QPointF( x, y ), l );
			y += 14;
		}
	}
	// Physics Sim HUD: the active tool, the state, and the solver's own health.
	if ( physicsPreview.active() && physicsShowStats ) {
		painter.setRenderHint( QPainter::Antialiasing, true );
		QFont f = painter.font();
		f.setPointSizeF( 8.5 );
		painter.setFont( f );
		const SimStats st = physicsPreview.stats();
		QStringList lines;
		lines << QStringLiteral( "%1%2%3" )
			.arg( PhysicsPreview::toolName( physicsPreview.tool() ) )
			.arg( physicsPreview.paused() ? QStringLiteral( "  [paused]" ) : QString() )
			.arg( physicsPreview.timeScale() < 0.999f
				? QStringLiteral( "  %1x" ).arg( double( physicsPreview.timeScale() ), 0, 'g', 2 )
				: QString() );
		lines << tr( "%1 bodies, %2 joints" ).arg( physicsPreview.bodyCount() )
					.arg( physicsPreview.jointCount() );
		/* Only what is not zero. A line reading "0 pinned, 0 balls, hand 0"
		 * is three facts that never change, and the overlay is already six
		 * deep before any of them.
		 */
		QStringList extra;
		if ( physicsPreview.pinnedCount() > 0 )
			extra << tr( "%1 pinned" ).arg( physicsPreview.pinnedCount() );
		if ( physicsPreview.propCount() > 0 )
			extra << tr( "%1 balls" ).arg( physicsPreview.propCount() );
		if ( physicsPreview.grabbing() )
			extra << tr( "hand %1" ).arg( double( physicsPreview.grabDepth() ), 0, 'f', 0 );
		if ( !extra.isEmpty() )
			lines << extra.join( QStringLiteral( ", " ) );
		if ( physicsPreview.frameCount() > 0 )
			lines << ( physicsPreview.frameIndex() >= 0
				? tr( "frame %1 of %2" ).arg( physicsPreview.frameIndex() + 1 )
					.arg( physicsPreview.frameCount() )
				: tr( "recording, %1 frames" ).arg( physicsPreview.frameCount() ) );
		lines << tr( "max speed %1 m/s" ).arg( double( st.maxSpeed ), 0, 'f', 2 );
		lines << tr( "joint error %1 m" ).arg( double( st.maxJointError ), 0, 'f', 4 );
		lines << tr( "%1 contacts, penetration %2 m" ).arg( st.contacts )
					.arg( double( st.maxPenetration ), 0, 'f', 4 );
		if ( !physicsPreview.gravityEnabled() )
			lines << tr( "gravity off" );
		if ( st.diverged )
			lines << tr( "DIVERGED at body %1" ).arg( st.worstBody );
		int y = 18;
		for ( const QString & l : std::as_const( lines ) ) {
			painter.setPen( QColor( 0, 0, 0, 200 ) );
			painter.drawText( QPointF( 11, y + 1 ), l );
			// the divergence line is the one that matters, so it is the one that
			// is not the same colour as everything else
			painter.setPen( ( st.diverged && l.startsWith( QLatin1String( "DIVERGED" ) ) )
				? QColor( 255, 120, 110 ) : QColor( 210, 220, 240 ) );
			painter.drawText( QPointF( 10, y ), l );
			y += 14;
		}
	}
	// The name of the bone being dragged, at the bone:
	// The packfile carries no names -- hkaSkeleton's are null on every corpus bone -- so this comes from
	// the NIF node the collision object targets, and it is the only way to know which limb is in hand on a
	// rig of 39.
	if ( physicsPreview.active() && physicsPreview.grabbing() ) {
		const int held = physicsPreview.grabbedBody();
		QString name = physicsPreview.bodyName( held );
		if ( name.isEmpty() )
			name = tr( "body %1" ).arg( held );
		QPointF sp;
		if ( worldToScreen( physicsPreview.sim().toWorld( held, Vector3() )
				* PhysicsPreview::SCALE, sp ) ) {
			painter.setRenderHint( QPainter::Antialiasing, true );
			QFont f = painter.font();
			f.setPointSizeF( 9.0 );
			f.setBold( true );
			painter.setFont( f );
			const QPointF at = sp + QPointF( 12, -10 );
			painter.setPen( QColor( 0, 0, 0, 220 ) );
			painter.drawText( at + QPointF( 1, 1 ), name );
			painter.setPen( QColor( 255, 184, 70 ) );
			painter.drawText( at, name );
		}
	}
	// Pose Mode bone name labels. With the Names toggle on, every bone is
	// labelled; the hovered bone is ALWAYS labelled (a hover tooltip under
	// the cursor) even when the toggle is off.
	if ( ( poseMode || skeletonView ) && model && !poseBones.isEmpty() ) {
		painter.setRenderHint( QPainter::Antialiasing, true );
		QFont f = painter.font();
		f.setPointSizeF( 8.0 );
		painter.setFont( f );
		auto label = [&]( int b, bool underCursor ) {
			Node * n = scene->getNode( model, model->getBlockIndex( b ) );
			if ( !n )
				return;
			QPointF sp;
			if ( !worldToScreen( n->worldTrans().translation, sp ) )
				return;
			const QString name = model->get<QString>( model->getBlockIndex( b ), "Name" );
			if ( name.isEmpty() )
				return;
			const bool hot = ( b == objActive || b == poseHoverBone );
			// hovered label sits just BELOW the joint, others to the right
			const QPointF off = underCursor ? QPointF( -1, 15 ) : QPointF( 6, 3 );
			painter.setPen( QColor( 0, 0, 0, 200 ) );
			painter.drawText( sp + off + QPointF( 1, 1 ), name );
			painter.setPen( hot ? QColor( 255, 200, 90 ) : QColor( 200, 216, 255 ) );
			painter.drawText( sp + off, name );
		};
		// Names are always on in the Skeleton Manager: reading the rig is the entire job there, and an
		// unlabelled armature is a puzzle.
		if ( poseShowBoneNames || skeletonView )
			for ( int b : poseBones )
				if ( b != poseHoverBone )
					label( b, false );
		if ( poseHoverBone >= 0 )
			label( poseHoverBone, true );   // always, and under the cursor
	}
	paintSkeletonOverlayNames( painter );
	if ( !modPickNote.isEmpty() ) {
		// one plain line, top left: accent ink on a dark shadow, as the other view notes
		painter.setRenderHint( QPainter::TextAntialiasing, true );
		const QPointF at( 12, 22 );
		painter.setPen( QColor( 0, 0, 0, 210 ) );
		painter.drawText( at + QPointF( 1, 1 ), modPickNote );
		painter.setPen( QColor( wwSkinColor( "accent" ) ) );
		painter.drawText( at, modPickNote );
	}
}

void GLView::paintHudTools( QPainter & painter )
{
	const bool drawSnapMarker = snapIndicator && ( gizmoMode != 0 || elemTransform );
	if ( drawSnapMarker ) {
		// Blender snap marker: orange square outline + white center dot
		QPointF sp;
		if ( worldToScreen( snapIndicatorPos, sp ) ) {
			painter.setRenderHint( QPainter::Antialiasing, true );
			float r = 7.0f;
			painter.setPen( QPen( QColor( 0xFF, 0x9D, 0x00, 235 ), 2.0 ) );
			painter.setBrush( Qt::NoBrush );
			painter.drawRect( QRectF( sp.x() - r, sp.y() - r, r * 2.0, r * 2.0 ) );
			painter.setPen( Qt::NoPen );
			painter.setBrush( QColor( 255, 255, 255, 235 ) );
			painter.drawEllipse( sp, 1.8, 1.8 );
		}
	}
	if ( boxSelectDrag ) {
		// Blender box-select rectangle: faint fill + dashed white outline
		painter.setRenderHint( QPainter::Antialiasing, false );
		QRect r = QRect( boxSelectStart, boxSelectCur ).normalized();
		painter.setPen( QPen( QColor( 255, 255, 255, 235 ), 1.0, Qt::DashLine ) );
		painter.setBrush( QColor( 255, 255, 255, 26 ) );
		painter.drawRect( r );
	}
	if ( circleSelecting ) {
		// Blender circle-select brush: dashed white circle following the cursor
		painter.setRenderHint( QPainter::Antialiasing, true );
		painter.setPen( QPen( QColor( 255, 255, 255, 235 ), 1.0, Qt::DashLine ) );
		painter.setBrush( ( circlePainting || circleErasing )
			? QBrush( QColor( 255, 255, 255, 18 ) ) : QBrush( Qt::NoBrush ) );
		painter.drawEllipse( circleSelectPos, qreal( circleSelectRadius ), qreal( circleSelectRadius ) );
	}
	if ( knifeActive ) {
		// Blender knife: white cut line, green squares on committed points (snapped ones filled), dashed
		// rubber band to the hover point.
		painter.setRenderHint( QPainter::Antialiasing, true );
		// a point can fail to project after an MMB orbit puts it behind
		// the camera: segments touching such a point are simply not drawn
		QVector<QPointF> kscr( knifePoints.size() );
		QVector<bool> kok( knifePoints.size() );
		for ( int i = 0; i < knifePoints.size(); i++ )
			kok[i] = worldToScreen( knifePoints.at( i ).world, kscr[i] );
		painter.setPen( QPen( QColor( 255, 255, 255, 240 ), 1.6 ) );
		for ( int i = 0; i + 1 < kscr.size(); i++ )
			if ( kok.at( i ) && kok.at( i + 1 ) )
				painter.drawLine( kscr.at( i ), kscr.at( i + 1 ) );
		if ( knifeHoverValid && !kscr.isEmpty() && kok.constLast() ) {
			QPointF hp;
			if ( worldToScreen( knifeHoverPt.world, hp ) ) {
				painter.setPen( QPen( QColor( 255, 255, 255, 200 ), 1.2, Qt::DashLine ) );
				painter.drawLine( kscr.constLast(), hp );
			}
		}
		const QColor snapGreen( 0x39, 0xE0, 0x63, 245 );
		for ( int i = 0; i < kscr.size(); i++ ) {
			if ( !kok.at( i ) )
				continue;
			const KnifePoint & kp = knifePoints.at( i );
			const bool snapped = ( kp.snapVert >= 0 || kp.edgeA >= 0 );
			painter.setPen( QPen( snapGreen, 1.4 ) );
			painter.setBrush( snapped ? QBrush( snapGreen ) : QBrush( Qt::NoBrush ) );
			const float r = 3.0f;
			painter.drawRect( QRectF( kscr.at( i ).x() - r, kscr.at( i ).y() - r, r * 2.0, r * 2.0 ) );
		}
		if ( knifeHoverValid ) {
			QPointF hp;
			if ( worldToScreen( knifeHoverPt.world, hp ) ) {
				const bool snapped = ( knifeHoverPt.snapVert >= 0 || knifeHoverPt.edgeA >= 0 );
				painter.setPen( QPen( snapped ? snapGreen : QColor( 255, 255, 255, 235 ), 1.4 ) );
				painter.setBrush( Qt::NoBrush );
				painter.drawEllipse( hp, 4.0, 4.0 );
			}
		}
	}
	if ( loopCutActive && loopCutShape >= 0
		&& !loopCutRingEdges.isEmpty() ) {
		// Blender loop-cut preview: the would-be loop(s) in yellow, glued
		// to the surface (positions re-derived + re-projected per frame)
		if ( Shape * ps = shapeForBlock( loopCutShape ) ) {
			painter.setRenderHint( QPainter::Antialiasing, true );
			painter.setPen( QPen( QColor( 255, 204, 0, 235 ), 1.8 ) );
			const Transform pwt = shapeRenderTrans( ps );
			const int nEdges = loopCutRingEdges.size();
			const int nvv = ps->verts.size();
			for ( int k = 0; k < loopCutCuts; k++ ) {
				const float t = float( k + 1 ) / float( loopCutCuts + 1 );
				QVector<QPointF> pts( nEdges );
				QVector<bool> ok( nEdges );
				for ( int i = 0; i < nEdges; i++ ) {
					const int a = loopCutRingEdges.at( i ).first;
					const int b = loopCutRingEdges.at( i ).second;
					ok[i] = ( a >= 0 && b >= 0 && a < nvv && b < nvv );
					if ( !ok.at( i ) )
						continue;
					const Vector3 w = pwt * ( editVertexLocal( ps, a ) * ( 1.0f - t )
						+ editVertexLocal( ps, b ) * t );
					ok[i] = worldToScreen( w, pts[i] );
				}
				const int nSeg = loopCutClosed ? nEdges : nEdges - 1;
				for ( int i = 0; i < nSeg; i++ ) {
					const int j = ( i + 1 ) % nEdges;
					if ( ok.at( i ) && ok.at( j ) )
						painter.drawLine( pts.at( i ), pts.at( j ) );
				}
				// single-edge fallback (plain triangles): the "loop" is
				// one vertex per cut — preview as dots on the edge
				if ( nEdges == 1 && ok.at( 0 ) ) {
					painter.setBrush( QColor( 255, 204, 0, 235 ) );
					painter.drawEllipse( pts.at( 0 ), 3.5, 3.5 );
					painter.setBrush( Qt::NoBrush );
				}
			}
		}
	}
	if ( riggingWeightPaintMode && riggingWeightPaintBrushEnabled && !freeCamera ) {
		// Cyan distinguishes weight painting from the white selection brush.
		painter.setRenderHint( QPainter::Antialiasing, true );
		painter.setPen( QPen( QColor( 0x39, 0xD9, 0xFF, 245 ), 1.5, Qt::DashLine ) );
		painter.setBrush( riggingWeightPaintStroke
			? QBrush( QColor( 0x39, 0xD9, 0xFF, 28 ) ) : QBrush( Qt::NoBrush ) );
		painter.drawEllipse( riggingWeightPaintPos, qreal( riggingWeightPaintRadius ),
			qreal( riggingWeightPaintRadius ) );
	}
	if ( vertexPaintMode && vertexPaintBrushEnabled && !freeCamera ) {
		painter.setRenderHint( QPainter::Antialiasing, true );
		painter.setPen( QPen( QColor( 0xFF, 0x9D, 0x3D, 245 ), 1.5, Qt::DashLine ) );
		painter.setBrush( vertexPaintStroke
			? QBrush( QColor( 0xFF, 0x9D, 0x3D, 28 ) ) : QBrush( Qt::NoBrush ) );
		painter.drawEllipse( vertexPaintPos, qreal( vertexPaintRadius ), qreal( vertexPaintRadius ) );
	}
	if ( segmentPaintMode && segmentPaintBrushEnabled && !freeCamera ) {
		painter.setRenderHint( QPainter::Antialiasing, true );
		painter.setPen( QPen( QColor( 0x57, 0xE3, 0x68, 245 ), 1.5, Qt::DashLine ) );
		painter.setBrush( segmentPaintStroke
			? QBrush( QColor( 0x57, 0xE3, 0x68, 28 ) ) : QBrush( Qt::NoBrush ) );
		painter.drawEllipse( segmentPaintPos, qreal( segmentPaintRadius ), qreal( segmentPaintRadius ) );
	}
}

void GLView::paintGL()
{
	wwWallStart( this );	// lane EMPTY240 item 1: the last paint's wall, start to start
	WwBetween::paintStart();	// lane EMPTY240 R5-3: the `between paints:` line
	struct WwWallEnd
	{
		~WwWallEnd() { wwWall().cur.finish = wwPaceNowS(); }
	} wwWallEnd;
	/* lane EMPTY240 ITEM 0: the next frame is queued when this one is done (build 71 waited for the 6 ms coarse timer:
	 * ~64 frames a second). R2-1: a cell view always (bungo's flight has no WW_FLY, so its clock read "stopped" and
	 * build 72 fell back to the timer); an editing view while something moves. Red WW_FRAMETIMER_RED=2 = build 72. */
	const bool wwPacerCell = scene && scene->nifModel && wwCellLightsFor( scene->nifModel );
	const bool wwPacerWants = WwFramePacer::wantsFrames( wwPacerCell, wwWorldClockLive(),
		( animState & AnimEnabled ) && ( animState & AnimPlay ) && scene && scene->timeMin() != scene->timeMax(),
		kbdState != 0, wwEnvInt( "WW_FRAMETIMER_RED" ) );
	wwPacerFrameStart( this, wwPacerWants, wwPacerCell );
	struct WwPacerEnd
	{
		GLView * v;
		bool wants;
		~WwPacerEnd() { wwPacerAfterPaint( v, wants ); }
	} wwPacerEnd{ this, wwPacerWants };
	CellSpeed::Acc speedAcc( "frames painted (paintGL, with first-use uploads)" );
	CellTexAhead::Frame texAheadFrame;   // a frame that loads no texture ends the read-ahead
	wwPaintCounter++;
	if ( vkPureMode && !glCtx ) {
		// Wave 150D.4: complete zero-GL Pure-Vulkan 1.2 Single-NIF, .BTO & Cell View paint path
		struct WwPureFirstFrame {
			bool first;
			~WwPureFirstFrame() { if ( first ) wwStartupMark( "first frame" ); }
		} wwPureFirstFrame{ wwPaintCounter == 1 };
		QElapsedTimer wwPureClock;
		wwPureClock.start();
		WwUp::Paint wwPureUpPaint( &PassTime::cacheCounts().texBytes );
		{
			PassTime::Zone wwZone( "stream evict" );
			wwCellStreamEvict();
		}
		PassTime::stream1PaintBegin();
		struct WwPureStream1End {
			GLView * v;
			QElapsedTimer & clock;
			~WwPureStream1End() {
				bool ready = false;
				if ( !PassTime::stream1Loaded() && v->model )
					ready = !cellStreamBusy( v->model ) && ( !cellStreamOn( v->model ) || cellStreamStats( v->model, false ).match );
				PassTime::stream1PaintEnd( ready, double( clock.nsecsElapsed() ) / 1.0e6 );
			}
		} wwPureStream1End{ this, wwPureClock };
		wwEnvChanged();
		PassTime::frameBegin();
		struct WwPurePassFrame {
			~WwPurePassFrame() {
				PassTime::frameEnd();
				extern bool wwStderrFrameFlush;
				if ( wwStderrFrameFlush )
					std::fflush( stderr );
			}
		} wwPurePassFrame;
		updatePending = 0;

		struct PureCleanViewMask {
			QVector<QPair<Scene *, Scene::SceneOptions>> saved;
			void add( Scene * s, bool on )
			{
				if ( !s )
					return;
				s->cleanView = on;
				if ( !on )
					return;
				saved.append( { s, s->options } );
				s->options = s->options & ~( Scene::ShowAxes | Scene::ShowGrid | Scene::ShowNodes | Scene::ShowCollision
					| Scene::ShowConstraints | Scene::ShowMarkers );
			}
			~PureCleanViewMask() { for ( const auto & p : saved ) p.first->options = p.second; }
		} pureCleanMask;
		pureCleanMask.add( scene, cleanView );

		if ( isDisabled || !scene )
			return;

		if ( doCompile ) [[unlikely]] {
			if ( doCompile > 1 ) [[unlikely]] {
				doCompile--;
				update();
				return;
			}
			isDisabled = true;
			if ( textures && model )
				textures->setNifFolder( model->getFolder() );
			wwVkDirectSceneClearCache();
			if ( model ) {
				scene->make( model );
				scene->transform( Transform(), scene->timeMin() );
			}
			axis = ( scene->bounds().radius <= 0 ) ? 1024.0 * scale() : scene->bounds().radius;
			if ( scene->timeMin() != scene->timeMax() ) {
				if ( doCenter || time < scene->timeMin() || time > scene->timeMax() )
					time = scene->timeMin();
				emit sequencesUpdated();
				announceSequenceCycle();
			} else {
				time = scene->timeMin();
				emit sequencesUpdated();
				if ( scene->timeMax() == 0 )
					emit sequencesDisabled( true );
			}
			emit sceneTimeChanged( time, scene->timeMin(), scene->timeMax() );
			isDisabled = false;
			doCompile = 0;
			postCompileRepaints = 2;
			wwFrameShotsArmed = true;
			wwPureClock.restart();
		}

		if ( doCenter ) {
			setCenter();
			doCenter = false;
		}
		if ( wwPin.active )
			wwApplyCameraPinNow();

		Transform viewTrans = viewTransform();
		if ( gizmoMode != 0 || elemTransform || riggingWeightPaintMode || vertexPaintMode || segmentPaintMode )
			scene->transformDirty = true;
		applyWorkspaceSkeleton( viewTrans );
		wwDoorLiveTick( scene, this );
		wwCellWorldAnimFrame( scene, time );
		wwEndlessSeaFollow( scene, viewTrans );
		scene->transform( viewTrans, time );
		wwCellCamDump( scene );

		const int pw = pixelWidth > 0 ? pixelWidth : std::max( int( devicePixelRatioF() * width() + 0.5 ), 1 );
		const int ph = pixelHeight > 0 ? pixelHeight : std::max( int( devicePixelRatioF() * height() + 0.5 ), 1 );
		if ( ph > 0 )
			aspect = GLdouble( pw ) / GLdouble( ph );

		const bool shView = wwShadowViewPass( scene );
		const bool dvView = wwDebugViewId() != 0;
		wwDebugViewFrame();
		const bool isPersp = ( perspectiveMode || view == ViewWalk || wwPathActive );
		const double fovDeg = wwPathActive ? double( wwPathFov ) : double( cfg.fov / Zoom );
		wwGameTaaArmJitter( !shView && !dvView );
		const Matrix4 proj = wwComputePureProjection( scene, axis, scale(), isPersp, fovDeg, Zoom, Dist, aspect, true );
		wwGameTaaArmJitter( false );
		scene->setPureProjection( proj );

		// Populate exact GlobalUniforms (zero GL calls — mirrors NifSkopeOpenGLContext::setViewTransform + paintGL)
		NifSkopeOpenGLContext::GlobalUniforms globalUbo {};
		{
			const float * r = scene->view.rotation.data();
			globalUbo.viewMatrix[0] = FloatVector4( r[0], r[3], r[6], 0.0f );
			globalUbo.viewMatrix[1] = FloatVector4( r[1], r[4], r[7], 0.0f );
			globalUbo.viewMatrix[2] = FloatVector4( r[2], r[5], r[8], 0.0f );

			FloatVector4 m[3];
			m[0] = FloatVector4::convertVector3( r );
			m[1] = FloatVector4::convertVector3( r + 3 );
			m[2] = FloatVector4::convertVector3( r + 6 );
			if ( int( cfg.upAxis ) == 0 ) {
				m[0].shuffleValues( 0xC9 );
				m[1].shuffleValues( 0xC9 );
				m[2].shuffleValues( 0xC9 );
			} else if ( int( cfg.upAxis ) == 1 ) {
				m[0].shuffleValues( 0xD2 );
				m[1].shuffleValues( 0xD2 );
				m[2].shuffleValues( 0xD2 );
			}
			const float totalEnvRot = envMapRotation + wwLookdevEnvRotation();
			const float r_c = float( std::cos( totalEnvRot * float( 3.1415926536 / 180.0 ) ) );
			const float r_s = float( std::sin( totalEnvRot * float( 3.1415926536 / 180.0 ) ) );
			m[0] = FloatVector4( m[0][0] * r_c - m[0][1] * r_s, m[0][0] * r_s + m[0][1] * r_c, m[0][2], m[0][3] );
			m[1] = FloatVector4( m[1][0] * r_c - m[1][1] * r_s, m[1][0] * r_s + m[1][1] * r_c, m[1][2], m[1][3] );
			m[2] = FloatVector4( m[2][0] * r_c - m[2][1] * r_s, m[2][0] * r_s + m[2][1] * r_c, m[2][2], m[2][3] );
			globalUbo.envMapRotation[0] = m[0];
			globalUbo.envMapRotation[1] = m[1];
			globalUbo.envMapRotation[2] = m[2];
			std::memcpy( &( globalUbo.projectionMatrix[0][0] ), proj.data(), sizeof( FloatVector4 ) * 4 );

			globalUbo.toneMapScale = toneMapping;
			globalUbo.brightnessScale = brightnessScale;
			globalUbo.glowScale = ( scene->hasOption( Scene::DoGlow ) ? glowScale : 0.0f );
			if ( const WwCellLighting * cl = wwCellLightsFor( scene->nifModel ) )
				globalUbo.glowScale *= wwPhysSkyOn() ? wwPhysEmitScale() : cl->glowScale;

			FloatVector4 mat_amb( 0.0f );
			FloatVector4 mat_diff( 0.0f );
			if ( scene->hasVisMode( Scene::VisSilhouette ) ) {
				globalUbo.brightnessScale = 0.0f;
			} else if ( scene->hasOption( Scene::DoLighting ) ) {
				if ( !frontalLight ) {
					Matrix lm;
					lm.fromEuler( deg2rad( declination ), 0.0f, deg2rad( planarAngle ) );
					FloatVector4 lightDir = FloatVector4::convertVector3( lm.data() + 6 );
					if ( cfg.upAxis == XAxis )
						lightDir.shuffleValues( 0xD2 );
					else if ( cfg.upAxis == YAxis )
						lightDir.shuffleValues( 0xC9 );
					globalUbo.lightSourcePosition[0] = globalUbo.viewMatrix[0] * lightDir[0];
					globalUbo.lightSourcePosition[0] += globalUbo.viewMatrix[1] * lightDir[1];
					globalUbo.lightSourcePosition[0] += globalUbo.viewMatrix[2] * lightDir[2];
				} else {
					globalUbo.lightSourcePosition[0] = FloatVector4( 0.0f, 0.0f, 1.0f, 0.0f );
				}
				mat_amb = FloatVector4( ambient );
				const FloatVector4 a6(  2.22062011f,  0.74144780f,  1.54254896f,  5.04086054f );
				const FloatVector4 a5( -8.61531450f, -2.99683819f,  1.07328175f, 15.77713878f );
				const FloatVector4 a4( 14.04554747f,  5.24041808f, -4.19602456f, 17.63027420f );
				const FloatVector4 a3(-12.84139010f, -5.38996620f, -4.89534064f,  7.70809183f );
				const FloatVector4 a2(  7.50629512f,  3.76745881f,  0.83151672f,  1.09740388f );
				const FloatVector4 a1( -2.98006874f, -1.86500227f,  3.00010002f,  1.26401749f );
				const FloatVector4 a0( 1.0f );
				FloatVector4 c( lightColor );
				c = ( ( ( ( ( c * a6 + a5 ) * c + a4 ) * c + a3 ) * c + a2 ) * c + a1 ) * c + a0;
				c = ( lightColor < 0.0f ? c.shuffleValues( 0x2C ) : c.shuffleValues( 0xF4 ) );
				mat_diff = c.maxValues( FloatVector4( 0.0f ) ).minValues( FloatVector4( 1.0f ) ) * brightnessL;
			} else {
				mat_amb = FloatVector4( 7.0f );
				mat_diff = FloatVector4( 0.0f );
			}
			if ( wwLookdevActive() && scene->hasOption( Scene::DoLighting ) && !scene->hasVisMode( Scene::VisSilhouette ) ) {
				float ld[3];
				float dif[4] = { mat_diff[0], mat_diff[1], mat_diff[2], mat_diff[3] };
				float amb[4] = { mat_amb[0], mat_amb[1], mat_amb[2], mat_amb[3] };
				wwLookdevLight( ld, dif, amb );
				globalUbo.lightSourcePosition[0] = globalUbo.viewMatrix[0] * ld[0];
				globalUbo.lightSourcePosition[0] += globalUbo.viewMatrix[1] * ld[1];
				globalUbo.lightSourcePosition[0] += globalUbo.viewMatrix[2] * ld[2];
				mat_diff = FloatVector4( dif[0], dif[1], dif[2], dif[3] );
				mat_amb = FloatVector4( amb[0], amb[1], amb[2], amb[3] );
			}
			globalUbo.lightSourceAmbient = mat_amb;
			globalUbo.lightSourceDiffuse[0] = mat_diff;
			globalUbo.glowScaleSRGB = float( std::sqrt( std::max( globalUbo.glowScale, 0.0f ) ) );
			globalUbo.viewportDimensions[0] = 0;
			globalUbo.viewportDimensions[1] = 0;
			globalUbo.viewportDimensions[2] = pw;
			globalUbo.viewportDimensions[3] = ph;
			globalUbo.doSkinning = std::int32_t( scene->hasOption( Scene::DoSkinning ) );
			globalUbo.sceneOptions = std::int32_t( scene->options );
			struct PureSettingsCache { int gen = 0, cubeMip = 1, steps = 200; float scale = 0.0f, off = 0.5f; };
			static PureSettingsCache pureSettings;
			if ( pureSettings.gen != wwPureSettingsGen() ) {
				QSettings s;
				pureSettings.cubeMip = std::clamp<int>( s.value( "Settings/Render/General/Cube Map Bgnd", 1 ).toInt(), -1, 6 );
				pureSettings.steps = std::clamp<int>( s.value( "Settings/Render/General/Sf Parallax Steps", 200 ).toInt(), 16, 512 );
				pureSettings.scale = s.value( "Settings/Render/General/Sf Parallax Scale", 0.0f ).toFloat();
				pureSettings.off = s.value( "Settings/Render/General/Sf Parallax Offset", 0.5f ).toFloat();
				pureSettings.gen = wwPureSettingsGen();
			}
			globalUbo.cubeBgndMipLevel = pureSettings.cubeMip;
			globalUbo.sfParallaxMaxSteps = pureSettings.steps;
			globalUbo.sfParallaxScale = pureSettings.scale;
			globalUbo.sfParallaxOffset = pureSettings.off;
		}

		float clearRgba[4] = { cfg.background.red(), cfg.background.green(), cfg.background.blue(), cfg.background.alpha() };
		if ( scene->hasVisMode( Scene::VisSilhouette ) )
			clearRgba[0] = clearRgba[1] = clearRgba[2] = clearRgba[3] = 1.0f;

		wwCellCullFrame();
		wwCellCullCameraView( scene->view );
		wwCellUnderwaterFrame( scene );
		wwCellFlickerFrame( scene );
		wwCellXemiLightsFrame( scene );
		scene->objSelActive = !editMode;
		scene->hideAll = primaryHidden;
		scene->ghostAll = primaryGhosted;
		wwCellFarLodFrame( scene );

		// Wave 163B + 225: read Viewport Shading Popover dynamic properties and drive full Fusion Shaders suite
		const int wwShadeMode = property( "wwShadingMode" ).isValid() ? property( "wwShadingMode" ).toInt() : 1;
		const int wwFlatCh = property( "wwFlatChannel" ).isValid() ? std::clamp( property( "wwFlatChannel" ).toInt(), 0, 39 ) : 0;
		const bool wwSplitOn = property( "wwSplitView" ).toBool();
		{
			const bool physSky = property( "wwPhysicalSky" ).toBool();
			const bool wxOverride = property( "wwOverrideWeather" ).toBool();
			const double skyHour = property( "wwSkyHour" ).isValid() ? property( "wwSkyHour" ).toDouble() : 12.0;
			const double cloudDensity = property( "wwCloudDensity" ).isValid() ? std::clamp( property( "wwCloudDensity" ).toDouble(), 0.0, 1.0 ) : 0.35;
			const double fogDensity = property( "wwFogDensity" ).isValid() ? std::clamp( property( "wwFogDensity" ).toDouble(), 0.0, 1.0 ) : 0.15;
			const bool csmOn = property( "wwCascadedShadows" ).isValid() ? property( "wwCascadedShadows" ).toBool() : true;
			const bool ssShadOn = property( "wwScreenSpaceShadows" ).isValid() ? property( "wwScreenSpaceShadows" ).toBool() : true;
			const bool volClouds = property( "wwVolClouds" ).toBool();
			const bool volFog = property( "wwVolFog" ).toBool();
			const int aoMethod = property( "wwAoMethod" ).isValid() ? std::clamp( property( "wwAoMethod" ).toInt(), 0, 5 ) : 0;
			const bool ssgiOn = property( "wwSsgi" ).toBool();
			const bool rtxgiOn = property( "wwRtxgi" ).toBool();
			const bool bloomOn = property( "wwBloomGlare" ).toBool();
			const bool taaOn = property( "wwTaa" ).toBool();

			const bool splitHasRt = wwSplitOn
				&& ( property( "wwViewA" ).toInt() == -1 || property( "wwViewB" ).toInt() == -1 );
			const bool wantRtSuite = ( wwShadeMode == 1 || splitHasRt )
				&& ( physSky || volClouds || volFog || aoMethod > 0 || ssgiOn || rtxgiOn || bloomOn || taaOn );

			static int sPhysSky = -1, sCsm = -1, sSsShad = -1, sWxOverride = -1;
			static int sVolClouds = -1, sVolFog = -1, sSsgi = -1, sRtxgi = -1, sBloom = -1, sTaa = -1, sAo = -1;
			static double sSkyHour = -1.0, sCloudDensity = -1.0, sFogDensity = -1.0;

			if ( scene && scene->nifModel ) {
				const WwCellLighting * curCl = wwCellLightsFor( scene->nifModel );
				if ( wantRtSuite ) {
					if ( !curCl ) {
						WwCellLighting L {};
						L.interior = false;
						L.showSky = true;
						L.skyLighting = true;
						L.useSkyLighting = true;
						L.hasImageSpace = true;
						L.summary = QStringLiteral( "standalone-realtime-suite" );
						wwCellLightsPublish( scene->nifModel, L );
						wwSetSceneMode( WwSceneLookdev );
						wwCellLightsSetOn( true );
						wwCellSsrSetOn( true );
						wwCellImageSpaceSetOn( true );
						wwPhysSetMaster( 1 );
						// Wave 278S: Force full re-apply of sky/clouds/sun/fog/effects whenever re-entering Real-Time from Path Traced or Flat
						sPhysSky = sCsm = sSsShad = sWxOverride = -1;
						sVolClouds = sVolFog = sSsgi = sRtxgi = sBloom = sTaa = sAo = -1;
						sSkyHour = sCloudDensity = sFogDensity = -1.0;
					}
				} else if ( curCl && curCl->summary == QLatin1String( "standalone-realtime-suite" ) ) {
					wwCellLightsRemove( scene->nifModel );
					wwSetSceneMode( WwSceneStudio );
					wwLookdevSetSky( false );
					wwLookdevSetClouds( false );
					wwLookdevSetFog( false );
					wwVolAirSetOn( false );
					sPhysSky = sCsm = sSsShad = sWxOverride = -1;
					sVolClouds = sVolFog = sSsgi = sRtxgi = sBloom = sTaa = sAo = -1;
					sSkyHour = sCloudDensity = sFogDensity = -1.0;
				}
			}

			if ( wantRtSuite ) {

				if ( int( physSky ) != sPhysSky ) {
					sPhysSky = int( physSky );
					wwSetSceneMode( WwSceneLookdev );
					wwCellImageSpaceSetOn( true );
					wwPhysSetMaster( 1 );
					wwAtmoSetTier( physSky ? 3 : 0 );
					wwAtmoSetAp( physSky ? 1 : 0 );
					wwAtmoSetSun( physSky ? 2 : 0 );
					wwAtmoSetNight( physSky ? 1 : 0 );
					wwAtmoSetGi( physSky ? 1 : 0 );
					wwLookdevSetSky( physSky );
					wwLookdevSetSun( physSky );
					wwLookdevSetMoon( physSky );
					if ( physSky && wwLookdevWeatherKey().isEmpty() ) {
						// Wave 279C: Default to CommonwealthClear (which exists in Fallout4.esm and has a .recx)
						// only when no weather is already selected, so user-picked weathers persist across mode switches.
						const QVector<WwWeatherEntry> ws = wwLookdevWeathers();
						const WwWeatherEntry * pick = nullptr;
						for ( const WwWeatherEntry & e : ws ) {
							if ( e.edid.compare( QLatin1String( "CommonwealthClear" ), Qt::CaseInsensitive ) == 0 ) {
								pick = &e;
								break;
							}
							if ( !pick && e.edid.compare( QLatin1String( "CommonwealthOvercast" ), Qt::CaseInsensitive ) == 0 )
								pick = &e;
						}
						if ( !pick && !ws.isEmpty() )
							pick = &ws.first();
						if ( pick )
							wwLookdevSetWeather( QStringLiteral( "%1 [%2]" ).arg( pick->edid ).arg( pick->formID, 8, 16, QLatin1Char( '0' ) ) );
					}
				}
				if ( std::abs( skyHour - sSkyHour ) > 1e-3 ) {
					sSkyHour = skyHour;
					// Wave 281B: a pinned WW_LOOKDEV_HOUR (harness, path hour step) wins over the viewport's hour
					// property, which was pushed on the first frame and so undid every harness hour pin
					if ( wwEnvStr( "WW_LOOKDEV_HOUR" ).trimmed().isEmpty() )
						wwLookdevSetHour( skyHour );
				}
				if ( int( wxOverride ) != sWxOverride ) {
					sWxOverride = int( wxOverride );
					if ( !wxOverride ) {
						// Wave 253: Clear cloud/fog slider overrides so the selected weather + time of day drive clouds/fog/haze natively
						wwSwitchSet( QByteArrayLiteral( "WW_WX_CLOUD_COVERAGE" ), QByteArray(), true );
						wwSwitchSet( QByteArrayLiteral( "WW_WX_CLOUD_DENSITY" ), QByteArray(), true );
						wwSwitchSet( QByteArrayLiteral( "WW_WX_AIR_DENSITY" ), QByteArray(), true );
						wwSwitchSet( QByteArrayLiteral( "WW_WX_FOG_MAX" ), QByteArray(), true );
						wwSwitchSet( QByteArrayLiteral( "WW_WX_HAZE_VISIBILITY" ), QByteArray(), true );
						wwSwitchSet( QByteArrayLiteral( "WW_WX_HAZE_HEIGHT" ), QByteArray(), true );
						sCloudDensity = -1.0;
						sFogDensity = -1.0;
					}
				}
				if ( wxOverride && std::abs( cloudDensity - sCloudDensity ) > 1e-3 ) {
					sCloudDensity = cloudDensity;
					// Wave 278C: Smooth physical sweep from clear sky (0%) -> fair-weather cumulus (25%) ->
					// broken stratocumulus (50%) -> heavy broken clouds (75%) -> full overcast (100%).
					const double cov = ( cloudDensity <= 1e-3 ) ? 0.0 : std::clamp( cloudDensity * 0.92, 0.0, 0.95 );
					const double dens = ( cloudDensity <= 1e-3 ) ? 0.0 : std::clamp( 0.35 + cloudDensity * 0.95, 0.0, 1.35 );
					wwSwitchSet( QByteArrayLiteral( "WW_WX_CLOUD_COVERAGE" ), QByteArray::number( cov, 'f', 3 ), false );
					wwSwitchSet( QByteArrayLiteral( "WW_WX_CLOUD_DENSITY" ), QByteArray::number( dens, 'f', 3 ), false );
				}
				if ( wxOverride && std::abs( fogDensity - sFogDensity ) > 1e-3 ) {
					sFogDensity = fogDensity;
					// Wave 278N: Drive hazeVisibility + hazeHeight directly (matching Fusion Shaders .recx
					// CommonwealthClear 30km/1200m -> CommonwealthMisty 3km/200m -> CommonwealthFoggy 300m/120m)
					// and let cellvolair's physBase derive sigma0 from Koschmieder visibility so volAir and
					// atmo_ap stay in exact physical lockstep with zero blue-veil overshoot.
					const double hazeVisM = ( fogDensity <= 1e-3 )
						? 100000.0
						: std::clamp( 60000.0 * std::pow( 0.025, fogDensity ), 1500.0, 100000.0 );
					const double hazeHeightM = std::clamp( 1200.0 * std::pow( 0.10, fogDensity ), 120.0, 1200.0 );
					wwSwitchSet( QByteArrayLiteral( "WW_WX_AIR_DENSITY" ), QByteArray(), true );
					wwSwitchSet( QByteArrayLiteral( "WW_WX_FOG_MAX" ), QByteArray::number( fogDensity, 'f', 3 ), false );
					wwSwitchSet( QByteArrayLiteral( "WW_WX_HAZE_VISIBILITY" ), QByteArray::number( hazeVisM, 'f', 1 ), false );
					wwSwitchSet( QByteArrayLiteral( "WW_WX_HAZE_HEIGHT" ), QByteArray::number( hazeHeightM, 'f', 1 ), false );
				}
				const int wantCsm = ( physSky && csmOn ) ? 1 : 0;
				if ( wantCsm != sCsm ) {
					sCsm = wantCsm;
					wwLookdevSetShadows( wantCsm != 0 );
					wwShadowSetCascadeTier( wantCsm ? 3 : 0 );
				}
				const int wantSsShad = ( physSky && ssShadOn ) ? 1 : 0;
				if ( wantSsShad != sSsShad ) {
					sSsShad = wantSsShad;
					wwShadowSetContactTier( wantSsShad ? 3 : 0 );
				}
				// Wave 278E: Clouds and atmospheric fog require Physical Sky ON and respect their explicit toggles,
				// preventing daylight fog from leaking over the dark-grey Studio backdrop when Physical Sky is OFF.
				const bool wantClouds = physSky && volClouds && ( !wxOverride || cloudDensity > 0.01 );
				if ( int( wantClouds ) != sVolClouds ) {
					sVolClouds = int( wantClouds );
					wwLookdevSetClouds( wantClouds );
					wwCloudMapSetTier( wantClouds ? 3 : 0 );
					wwCloudVolSetTier( wantClouds ? 3 : 0 );
					wwCloudVolSetVariety( wantClouds ? 1 : 0 );
					wwCloudShadowSetTier( wantClouds ? 2 : 0 );
				}
				const bool wantFog = physSky && volFog && ( !wxOverride || fogDensity > 0.01 );
				if ( int( wantFog ) != sVolFog ) {
					sVolFog = int( wantFog );
					wwLookdevSetFog( wantFog );
					wwVolAirSetOn( wantFog );
					wwVolAirSetFarTier( wantFog ? 3 : 0 );
					wwVolAirSetDriftOn( wantFog );
				}
				if ( aoMethod != sAo ) {
					sAo = aoMethod;
					wwCellAoSetOn( aoMethod > 0 );
					if ( aoMethod == 1 || aoMethod == 2 ) wwCellAoSetMethod( WwAoGtao );
					else if ( aoMethod == 3 || aoMethod == 4 ) wwCellAoSetMethod( WwAoXeGtao );
					else if ( aoMethod == 5 ) wwCellAoSetMethod( WwAoHbao );
				}
				if ( int( ssgiOn ) != sSsgi ) {
					sSsgi = int( ssgiOn );
					wwCellSsgiSetOn( ssgiOn );
				}
				// Wave 278G: RTXGI (DDGI probe volume) requires a loaded worldspace cell; skip on standalone NIFs
				// to eliminate 50k+ wasted `cellGiHalf / cellDdgiAtlas [no owner]` lookups per few seconds.
				const bool isStandaloneSuite = ( scene && scene->nifModel
					&& wwCellLightsFor( scene->nifModel )
					&& wwCellLightsFor( scene->nifModel )->summary == QLatin1String( "standalone-realtime-suite" ) );
				const int wantRtxgi = ( rtxgiOn && !isStandaloneSuite ) ? 1 : 0;
				if ( wantRtxgi != sRtxgi ) {
					sRtxgi = wantRtxgi;
					rtddgiCellSetOn( wantRtxgi != 0 );
				}
				if ( int( bloomOn ) != sBloom ) {
					sBloom = int( bloomOn );
					WwCellBloomSettings bs = wwCellBloomSettings();
					bs.fo4cs = bloomOn;
					bs.glare = bloomOn;
					wwCellBloomSet( bs );
				}
				if ( int( taaOn ) != sTaa ) {
					sTaa = int( taaOn );
					wwGameTaaSetOn( taaOn );
				}
			}
		}
		// Wave 243A: Re-sync GlobalUniforms sun direction/color/ambient after wantRtSuite updates lookdev hour/weather/mode
		if ( wwLookdevActive() && scene->hasOption( Scene::DoLighting ) && !scene->hasVisMode( Scene::VisSilhouette ) ) {
			float ld[3];
			float dif[4] = { globalUbo.lightSourceDiffuse[0][0], globalUbo.lightSourceDiffuse[0][1],
				globalUbo.lightSourceDiffuse[0][2], globalUbo.lightSourceDiffuse[0][3] };
			float amb[4] = { globalUbo.lightSourceAmbient[0], globalUbo.lightSourceAmbient[1],
				globalUbo.lightSourceAmbient[2], globalUbo.lightSourceAmbient[3] };
			wwLookdevLight( ld, dif, amb );
			globalUbo.lightSourcePosition[0] = globalUbo.viewMatrix[0] * ld[0];
			globalUbo.lightSourcePosition[0] += globalUbo.viewMatrix[1] * ld[1];
			globalUbo.lightSourcePosition[0] += globalUbo.viewMatrix[2] * ld[2];
			globalUbo.lightSourceDiffuse[0] = FloatVector4( dif[0], dif[1], dif[2], dif[3] );
			globalUbo.lightSourceAmbient = FloatVector4( amb[0], amb[1], amb[2], amb[3] );
		}
		{
			int vw = 0, vh = 0;
			WwVkPresent::viewSize( vw, vh );
			const float pxW = float( vw > 0 ? vw : std::max( int( width() * devicePixelRatioF() + 0.5 ), 1 ) );
			if ( wwSplitOn ) {
				const int viewA = property( "wwViewA" ).isValid() ? property( "wwViewA" ).toInt() : ( wwShadeMode == 0 ? wwFlatCh : ( wwShadeMode == 2 ? -2 : -1 ) );
				const int viewB = property( "wwViewB" ).isValid() ? property( "wwViewB" ).toInt() : wwFlatCh;
				const int chA = ( viewA >= 0 ) ? std::clamp( viewA, 0, 39 ) : 255;
				const int chB = ( viewB >= 0 ) ? std::clamp( viewB, 0, 39 ) : 255;
				const int packed = 0x10000 | ( chA & 0xFF ) | ( ( chB & 0xFF ) << 8 );
				wwVkSetFlatSplit( wwSplitPos * pxW, packed );
			} else {
				const float splitX = ( wwShadeMode == 0 ) ? 1.0e9f : -1.0f;
				wwVkSetFlatSplit( splitX, wwFlatCh );
			}
		}

		const bool isCellScene = wwCellLightsWanted( scene );
		std::string pureWhy;
		const bool painted = isCellScene
			? wwVkCellPaintScene( this, scene, proj, viewTrans.toMatrix4(), Pos, clearRgba, globalUbo, shView, dvView, pureWhy )
			: wwVkDirectPaintScene( this, scene, proj, viewTrans.toMatrix4(), Pos, clearRgba, globalUbo, pureWhy );
		if ( !painted && !pureWhy.empty() )
			std::fprintf( stderr, "vk pure paint: %s\n", pureWhy.c_str() );
		if ( isCellScene )
			wwCellGrassFrameEnd();
		// Wave 275: Draw Pure-Vulkan editor overlays (object-mode selection outline, transform gizmos,
		// edit-mode highlights) — paintEditorOverlays already routes all draws through vkedovl (0 GL calls).
		if ( !scene->selecting ) {
			WwVkPresent::edOvlBegin( proj.data(), 4.0f );
			scene->vkEdOvlActive = true;
			paintEditorOverlays( viewTrans );
			scene->vkEdOvlActive = false;
			std::string ovlWhy;
			WwVkPresent::edOvlFlush( ovlWhy );
		}

		// 2D QPainter HUD onto pure-Vulkan CPU overlay image (vkoverlay.inc, zero GL)
		WW_SWITCH_STATIC( bool, purePassTimeClean, wwEnvInt( "WW_RENDER_CLEAN" ) == 1 );
		QString fpsLine;
		if ( !purePassTimeClean && !scene->selecting && wwFps().on ) {
			WwFpsMeter & fm = wwFps();
			if ( !fm.win.isValid() )
				fm.win.start();
			fm.frames++;
			fm.cpuMs += double( wwPureClock.nsecsElapsed() ) * 1.0e-6;
			const double vkGpu = WwVkPresent::lastFrameGpuMs();
			if ( vkGpu >= 0.0 ) {
				fm.gpuMs += vkGpu;
				fm.gpuN++;
			}
			const qint64 ms = fm.win.elapsed();
			if ( ms >= 500 ) {
				QString ramStr;
#ifdef Q_OS_WIN
				PROCESS_MEMORY_COUNTERS pmc {};
				if ( GetProcessMemoryInfo( GetCurrentProcess(), &pmc, sizeof( pmc ) ) ) {
					const double mb = double( pmc.WorkingSetSize ) / ( 1024.0 * 1024.0 );
					ramStr = ( mb >= 1024.0 )
						? QStringLiteral( " - %1 GB RAM" ).arg( mb / 1024.0, 0, 'f', 2 )
						: QStringLiteral( " - %1 MB RAM" ).arg( std::llround( mb ) );
				}
#endif
				const QString gpuStr = fm.gpuN > 0
					? QStringLiteral( " - %1 ms GPU" ).arg( fm.gpuMs / double( fm.gpuN ), 0, 'f', 2 )
					: QString();
				fm.line = QStringLiteral( "%1 fps - %2 ms CPU%3%4" )
					.arg( double( fm.frames ) * 1000.0 / double( ms ), 0, 'f', 1 )
					.arg( fm.cpuMs / double( fm.frames ), 0, 'f', 2 )
					.arg( gpuStr, ramStr );
				// Wave 281A: WW_FPS_LOG=1 writes each 500 ms window's line to the notes (harness GPU cost A/B on Vulkan,
				// where WW_RENDER_GPUMS has no GL context to time)
				WW_SWITCH_STATIC( bool, fpsLog, wwEnvInt( "WW_FPS_LOG" ) == 1 );
				if ( fpsLog )
					qInfo().noquote() << QStringLiteral( "fps window: " ) + fm.line;
				fm.frames = 0;
				fm.cpuMs = 0.0;
				fm.gpuMs = 0.0;
				fm.gpuN = 0;
				fm.win.restart();
			}
			fpsLine = fm.line.isEmpty() ? QStringLiteral( "-- fps" ) : fm.line;
		}
		bool fpsInHeader = false;
		if ( auto * perfLbl = qobject_cast<QLabel *>( property( "wwPerfStatsLabel" ).value<QObject *>() ) ) {
			if ( !cleanView && !fpsLine.isEmpty() && perfLbl->isVisible() ) {
				const int availW = std::max( 0, perfLbl->width() - 12 );
				const QFontMetrics pfm( perfLbl->font() );
				QString shown = fpsLine;
				if ( availW > 24 && pfm.horizontalAdvance( shown ) > availW ) {
					QStringList parts = fpsLine.split( QStringLiteral( " - " ), Qt::SkipEmptyParts );
					while ( parts.size() > 1 && pfm.horizontalAdvance( shown ) > availW ) {
						parts.removeLast();
						shown = parts.join( QStringLiteral( " - " ) );
					}
					if ( pfm.horizontalAdvance( shown ) > availW )
						shown = pfm.elidedText( shown, Qt::ElideRight, availW );
				}
				if ( perfLbl->text() != shown )
					perfLbl->setText( shown );
				fpsInHeader = true;
			} else if ( cleanView || fpsLine.isEmpty() ) {
				if ( !perfLbl->text().isEmpty() )
					perfLbl->clear();
				fpsInHeader = true;
			}
		}
		// Wave 317q: the notes and tool overlays (paintHudNotes / paintHudTools), as the legacy route draws them
		const QString hudModPick = ( model && !purePassTimeClean ) ? cellModPickViewNote( model ) : QString();
		const QStringList hudPassTime = ( purePassTimeClean || scene->selecting ) ? QStringList() : PassTime::overlay();
		const std::vector<WwCellVolumeLabel> hudVolLabels = scene->selecting ? std::vector<WwCellVolumeLabel>()
			: wwCellVolumeViewLabels( scene->nifModel );
		if ( !cleanView && ( scene->hasOption( Scene::ShowAxes ) || ( model && showCursor ) || freeCamera || ( !fpsLine.isEmpty() && !fpsInHeader ) || wwSplitOn
			|| hudToolsActive() || !hudModPick.isEmpty() || !hudPassTime.isEmpty() || !hudVolLabels.empty() ) ) {
			if ( QPaintDevice * painterDevice = WwVkPresent::painterTarget( this ) ) {
				QPainter painter( painterDevice );
				if ( wwSplitOn ) {
					const qreal sx = qreal( wwSplitPos ) * qreal( width() );
					painter.setRenderHint( QPainter::Antialiasing, false );
					painter.setPen( QPen( QColor( 0, 0, 0, 170 ), 3.0 ) );
					painter.drawLine( QPointF( sx, 0.0 ), QPointF( sx, qreal( height() ) ) );
					painter.setPen( QPen( wwSplitDragging ? QColor( 77, 140, 255, 255 ) : QColor( 232, 236, 242, 235 ), 1.0 ) );
					painter.drawLine( QPointF( sx, 0.0 ), QPointF( sx, qreal( height() ) ) );
					painter.setRenderHint( QPainter::Antialiasing, true );
				} else if ( auto * pillW = qobject_cast<QWidget *>( property( "wwSplitPillWidget" ).value<QObject *>() ) ) {
					if ( pillW->isVisible() )
						pillW->hide();
				}
				if ( !fpsLine.isEmpty() && !fpsInHeader ) {
					painter.setRenderHint( QPainter::Antialiasing, true );
					painter.setRenderHint( QPainter::TextAntialiasing, true );
					QFont f( QStringLiteral( "Segoe UI" ) );
					f.setPointSizeF( 8.5 );
					f.setWeight( QFont::Medium );
					painter.setFont( f );
					const QFontMetricsF fm( f );
					const bool hasGizmo = scene->hasOption( Scene::ShowAxes ) && !navGizmoOff;
					const qreal maxPillW = std::max( 48.0, qreal( width() ) - 16.0 - ( hasGizmo ? 88.0 : 0.0 ) );
					QString fpsDraw = fpsLine;
					QStringList parts = fpsLine.split( QStringLiteral( "  " ), Qt::SkipEmptyParts );
					while ( parts.size() > 1 && fm.horizontalAdvance( fpsDraw ) + 14.0 > maxPillW ) {
						parts.removeLast();
						fpsDraw = parts.join( QStringLiteral( "  " ) );
					}
					const qreal pw = std::min( maxPillW, fm.horizontalAdvance( fpsDraw ) + 14.0 );
					const QRectF pr( 8.0, 8.0, pw, 20.0 );
					painter.setPen( Qt::NoPen );
					painter.setBrush( QColor( 18, 20, 24, 155 ) );
					painter.drawRoundedRect( pr, 4.0, 4.0 );
					painter.setPen( QColor( 195, 210, 228, 215 ) );
					painter.drawText( pr, Qt::AlignCenter, fm.elidedText( fpsDraw, Qt::ElideRight, std::max( 16.0, pw - 10.0 ) ) );
				}
				paintHudNotes( painter, hudVolLabels, hudModPick, hudPassTime );
				if ( model && showCursor )
					drawCursorOverlay( painter );
				if ( scene->hasOption( Scene::ShowAxes ) && !navGizmoOff )
					drawNavGizmo( painter );
				if ( freeCamera && showCrosshair ) {
					painter.setRenderHint( QPainter::Antialiasing, true );
					painter.setPen( QPen( QColor( 255, 255, 255, 220 ), 1.6 ) );
					QPointF c( width() * 0.5, height() * 0.5 );
					painter.drawLine( c - QPointF( 9, 0 ), c + QPointF( 9, 0 ) );
					painter.drawLine( c - QPointF( 0, 9 ), c + QPointF( 0, 9 ) );
				}
				paintHudTools( painter );
				painter.end();
				WwVkPresent::painterDone( painterDevice );
			}
		}

		// WW_FRAME_SHOTS capture via WwVkPresent::readViewFrame (zero GL)
		{
			WW_SWITCH_STATIC( QString, wwShotPrefix, wwEnvStr( "WW_FRAME_SHOTS" ) );
			WW_SWITCH_STATIC( int, wwShotMax, ( wwEnvIsSet( "WW_FRAME_SHOTS_MAX" )
				? wwEnvInt( "WW_FRAME_SHOTS_MAX" ) : 16 ) );
			static int wwPureShotCount = 0;
			if ( !wwShotPrefix.isEmpty() && wwFrameShotsArmed && wwPureShotCount < wwShotMax ) [[unlikely]] {
				wwPureShotCount++;
				std::vector<std::uint8_t> vkRgba;
				int vw = 0, vh = 0;
				std::string why;
				if ( WwVkPresent::readViewFrame( vkRgba, vw, vh, why ) && vw > 0 && vh > 0
					&& vkRgba.size() >= std::size_t( vw ) * std::size_t( vh ) * 4 ) {
					QImage( vkRgba.data(), vw, vh, vw * 4, QImage::Format_RGBA8888 )
						.save( QStringLiteral( "%1%2.png" ).arg( wwShotPrefix )
							.arg( wwPureShotCount, 3, 10, QLatin1Char( '0' ) ) );
				}
			}
		}

		// Wave 151B: automated Pure-Vulkan pick smoke hook (WW_PICK_CHECK=center or x,y)
		{
			WW_SWITCH_STATIC( QString, wwPickCheck, wwEnvStr( "WW_PICK_CHECK" ).trimmed() );
			static bool wwPickCheckDone = false;
			if ( !wwPickCheck.isEmpty() && !wwPickCheckDone && wwPaintCounter >= 5 && model
				&& ( !cellStreamOn( model ) || !cellStreamBusy( model ) ) ) [[unlikely]] {
				double px = width() * 0.5, py = height() * 0.5;
				if ( wwPickCheck.compare( QLatin1StringView( "center" ), Qt::CaseInsensitive ) != 0 ) {
					const QStringList parts = wwPickCheck.split( QLatin1Char( ',' ), Qt::SkipEmptyParts );
					if ( parts.size() == 2 ) {
						bool okX = false, okY = false;
						const double vx = parts[0].trimmed().toDouble( &okX );
						const double vy = parts[1].trimmed().toDouble( &okY );
						if ( okX && okY ) {
							px = vx;
							py = vy;
						}
					}
				}
				wwPickCheckDone = true;
				QTimer::singleShot( 0, this, [this, px, py]() {
					const QModelIndex idx = indexAt( QPointF( px, py ), false );
					const int blk = ( idx.isValid() && model ) ? model->getBlockNumber( model->getBlockIndex( idx ) ) : -1;
					const QString nm = ( blk >= 0 && model ) ? model->get<QString>( model->getBlockIndex( blk ), "Name" ) : QString();
					std::fprintf( stderr, "vk pickcheck: pos=(%.1f,%.1f) hit=%d block=%d name=%s\n",
						px, py, idx.isValid() ? 1 : 0, blk, nm.toUtf8().constData() );
					std::fflush( stderr );
				} );
			}
		}

		if ( postCompileRepaints > 0 ) {
			postCompileRepaints--;
			QTimer::singleShot( 16, this, [this]() { update(); } );
		}
		emit paintUpdate();
		return;
	}
	struct WwFirstFrame {	// lane STARTSPEED1: the start's last mark, when the first paint returns
		bool first;
		~WwFirstFrame() { if ( first ) wwStartupMark( "first frame" ); }
	} wwFirstFrame{ wwPaintCounter == 1 };
	QElapsedTimer wwStream1Clock;	// lane STREAM1: the whole paint, for the hitch figures
	wwStream1Clock.start();
	wwFpsGpuMark( 0 );	// lane MODULES1 item 7: F3's GPU ms
	wwGpuFrameBegin( Pos );	// lane EMPTY240 R2-3: the frames-in-flight cap and the `frame gpu longest:` window
	struct WwGpuFrameDone
	{
		~WwGpuFrameDone() { wwGpuFrameFinish(); }
	} wwGpuFrameDone;
	WwUp::Paint wwUpPaint( &PassTime::cacheCounts().texBytes );	// lane EMPTY240 R4-1: this paint's upload budget
	{
		PassTime::Zone wwZone( "stream evict" );
		wwCellStreamEvict();
	}
	// the streaming read-ahead's ready files go up before anything draws, a few MB a
	// paint (WW_TEX_PUMP_MB, default 24), so a cell that comes into view finds them loaded. Red: texpump.
	static const bool wwPumpRed = PassTime::stream1Red( "texpump" );
	if ( !wwPumpRed && textures && model && cellStreamOn( model ) ) {
		WW_SWITCH_STATIC( qint64, wwPumpMb, [] {	// follows a live set
			const int v = qEnvironmentVariableIntValue( "WW_TEX_PUMP_MB" );
			return qint64( v > 0 ? v : 24 );
		}() );
		textures->setPumpOwnsDrain( PassTime::stream1Loaded() );
		PassTime::Zone wwZone( "texture pump" );
		textures->wwPump( model, wwPumpMb << 20 );
	}
	PassTime::stream1PaintBegin();
	struct WwStream1End
	{
		GLView * v;
		QElapsedTimer & clock;
		~WwStream1End()
		{
			// ready = nothing queued or being written and, streaming, the block loaded is the one expected
			bool ready = false;
			if ( !PassTime::stream1Loaded() && v->model )
				ready = !cellStreamBusy( v->model ) && ( !cellStreamOn( v->model ) || cellStreamStats( v->model, false ).match );
			PassTime::stream1PaintEnd( ready, double( clock.nsecsElapsed() ) / 1.0e6 );
		}
	} wwStream1End{ this, wwStream1Clock };
	QElapsedTimer wwPaintClock;
	wwPaintClock.start();
	struct WwPaintTime
	{
		QElapsedTimer & clock;
		~WwPaintTime() { wwPaintNanos += clock.nsecsElapsed(); }
	} wwPaintTime{ wwPaintClock };
	wwEnvChanged();	// MODULES1 item 8: the env accessors' cache lives one frame at most (a backstop for any writer)
	// the frame's per-pass timers (one bool test while the Frame Timers row is off)
	wwWall().cur.begin = wwPaceNowS();
	{
		WwWallPart wallPart( wwWall().cur.timers );	// lane EMPTY240 R10-4: named out of other-in-frame
		PassTime::frameBegin();
	}
	wwStartStepBegin();	// lane VKFRAME1 build 91
	if ( scene && scene->textures ) {
		WwSlowStep slowStep( "texture parameter frame" );
		scene->textures->wwParamFrame();
	}	// the texture parameter shadow trusts nothing from an older frame
	wwStartStepEnd( 0 );
	struct WwPassFrame
	{
		~WwPassFrame()
		{
			const double t0 = wwPaceNowS();
			PassTime::frameEnd();
			wwWall().cur.end = wwPaceNowS();
			wwWall().cur.timers += wwWall().cur.end - t0;	// lane EMPTY240 R10-4
			wwWall().cur.passes = PassTime::lastFrameCpuSumMs() * 1e-3;
			extern bool wwStderrFrameFlush;	// the frame's log lines in one write
			if ( wwStderrFrameFlush )
				std::fflush( stderr );
		}
	} wwPassFrame;

	// RenderDoc capture of THIS context.
	static int wwRdcFrame = 0;
	const bool wwRdcHere = rdcArmed();
	if ( wwRdcHere ) [[unlikely]]
		rdcBeginFrame( QStringLiteral( "paint%1" ).arg( ++wwRdcFrame, 3, 10, QLatin1Char( '0' ) ) );
	struct WwRdcEnd
	{
		bool on;
		~WwRdcEnd() { if ( on ) rdcEndFrame(); }
	} wwRdcEnd{ wwRdcHere };

#if DEBUG_FRAME_TIME
	auto	prvTime = std::chrono::steady_clock::now();
#endif

	updatePending = 0;

	// TEMP DIAGNOSTIC (WW_GRID_PROBE): mark each frame and the framebuffer it targets, so the drawLines
	// entries in the same log can be attributed to a frame — and so it is visible whether the frame that
	// actually gets presented or grabbed contains any grid draw at all.
	{
		WW_SWITCH_STATIC( bool, wwGridProbe, wwEnvIsSet( "WW_GRID_PROBE" ) );
		static int wwFrame = 0;
		if ( wwGridProbe && wwFrame < 40 ) [[unlikely]] {
			wwFrame++;
			GLint probeFbo = 0;
			glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &probeFbo );
			QFile pf( QCoreApplication::applicationDirPath() + "/ww_grid_probe.log" );
			if ( pf.open( QIODevice::Append | QIODevice::Text ) )
				QTextStream( &pf ) << "== paintGL frame " << wwFrame
					<< " drawFbo=" << probeFbo
					<< " size=" << width() << "x" << height()
					<< " disabled=" << int( isDisabled )
					<< " haveRenderer=" << int( scene->haveRenderer() ) << " ==\n";
		}
	}

	glDisable( GL_FRAMEBUFFER_SRGB );
	glDepthMask( GL_TRUE );

	if ( isDisabled || !scene->haveRenderer() ) [[unlikely]] {
		glClearColor( cfg.background.red(), cfg.background.green(), cfg.background.blue(), cfg.background.alpha() );
		glClear( GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT );
		return;
	}
	// Clean View masks the overlay options for this frame only (the menus keep theirs), as
	// WW_RENDER_CLEAN does for harness shots; the selection goes too (Scene::cleanView)
	struct CleanViewMask
	{
		QVector<QPair<Scene *, Scene::SceneOptions>> saved;
		void add( Scene * s, bool on )
		{
			s->cleanView = on;
			if ( !on )
				return;
			saved.append( { s, s->options } );
			s->options = s->options & ~( Scene::ShowAxes | Scene::ShowGrid | Scene::ShowNodes | Scene::ShowCollision
				| Scene::ShowConstraints | Scene::ShowMarkers );
		}
		~CleanViewMask() { for ( const auto & p : saved ) p.first->options = p.second; }
	} cleanMask;
	cleanMask.add( scene, cleanView );

	// DO NOT add a per-frame scene->renderer->setViewport( 0, 0, pixelWidth,
	// pixelHeight ) here. Tried 2026-07-27 as "harmless hardening" for the startup
	// grid/axes defect and REVERTED: it changed all seven render-regression
	// baselines, because pixelWidth/pixelHeight do not necessarily equal the
	// viewport this frame is actually being drawn with (indexAt() sets its own for
	// the pick render, and DPR scaling differs), so forcing them every frame moves
	// the viewport. That part still stands.
	//
	// CORRECTION (07-27r): the second half of this comment used to say the
	// zero-viewport/NaN theory "was wrong", on the strength of a probe reading
	// (0,0,395,517) at the grid draw. That probe read the CPU-SIDE struct. A
	// RenderDoc capture of the line draw reads what the GPU actually got, and it
	// was 0,0,0,0 — the theory was right and the measurement was aimed at the
	// wrong side of the upload. Fixed in setGlobalUniforms(), which now falls back
	// to the live GL viewport when the value was never set; see the comment there.
	// Same class of mistake as the startup-grid bug of 07-11: printf cannot see a
	// cache-vs-GPU desync.

	// Clear Viewport
	if ( scene->hasVisMode(Scene::VisSilhouette) ) {
		glClearColor( 1.0f, 1.0f, 1.0f, 1.0f );
	}

	bool	clearNeeded = true;
	if ( !perspectiveMode || doCompile ) {
		glClear( GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT );
		clearNeeded = false;
	}

	// Compile the model
	if ( doCompile ) [[unlikely]] {
		if ( doCompile > 1 ) [[unlikely]] {
			doCompile--;
			update();
			return;
		}
		// avoid potential infinite recursion in case a message box is opened while initializing the scene
		isDisabled = true;
		textures->setNifFolder( model->getFolder() );
		{
			WwSlowStep slowStep( "scene make (a document compile)" );
			scene->make( model );
			scene->transform( Transform(), scene->timeMin() );
		}

		axis = (scene->bounds().radius <= 0) ? 1024.0 * scale() : scene->bounds().radius;

		if ( scene->timeMin() != scene->timeMax() ) {
			if ( doCenter || time < scene->timeMin() || time > scene->timeMax() )
				time = scene->timeMin();

			emit sequencesUpdated();
			// Scene::make picks the first sequence itself, so opening a file
			// selects one without ever passing through setSceneSequence.
			announceSequenceCycle();

		} else {
			time = scene->timeMin();
			emit sequencesUpdated();
			if ( scene->timeMax() == 0 ) {
				// No Animations in this NIF
				emit sequencesDisabled( true );
			}
		}
		emit sceneTimeChanged( time, scene->timeMin(), scene->timeMax() );
		isDisabled = false;
		doCompile = 0;
		// two corrective repaints after the compile; the startup grid/axes
		// defect (see WW_CHANGES 2026-07-17) is still open - a synthetic
		// current block was tried here and reverted: it did not heal the
		// grid in live use and framing the root broke setCenter()
		postCompileRepaints = 2;
		// THIS frame is the first one that presents the newly compiled document, so it is where the
		// WW_FRAME_SHOTS numbering starts (see the capture block at the end of paintGL).
		wwFrameShotsArmed = true;
	}

	// Center the model
	if ( doCenter ) {
		setCenter();
		doCenter = false;
	}

	// AND THEN THE PIN, because the block above is exactly what used to eat an explicit camera.
	if ( wwPin.active )
		wwApplyCameraPinNow();

	NifSkopeOpenGLContext *	cx = scene->renderer;

	// Transform the scene (viewTransform() must stay identical to this)
	Transform	viewTrans = viewTransform();

	// Modal gestures and paint strokes preview geometry by writing Shape data directly — force the full
	// propagation while one is live so nothing derived from it can go stale mid-gesture (the early-out in
	// Scene::transform only skips when scene content is untouched).
	if ( gizmoMode != 0 || elemTransform || riggingWeightPaintMode || vertexPaintMode || segmentPaintMode )
		scene->transformDirty = true;
	wwStartStepEnd( 1 );
	// Before anything transforms: pose the marked skeleton and hand its pose to
	// every scene that snaps to it. No-op, and costs one branch, when unmarked.
	{
		WwWallPart wallPart( wwWall().cur.transform );	// lane EMPTY240 R10-4: named out of other-in-frame
		{
			WwSlowStep slowStep( "workspace skeleton and live door" );
			applyWorkspaceSkeleton( viewTrans );
			wwDoorLiveTick( scene, this );	// the live door's pose (a no-op unless WW_CELL_DOOR_ANIM)
		}
		{
			WwSlowStep slowStep( "cell world animation" );
			wwCellWorldAnimFrame( scene, time );	// a cell's world clock (a no-op unless World animation)
		}
		{
			WwSlowStep slowStep( "endless sea follow" );
			wwEndlessSeaFollow( scene, viewTrans );	// lane FARSEA1: the endless sea to the camera's step (a no-op without one)
		}
		WwSlowStep slowStep( "scene transform" );
		scene->transform( viewTrans, time );
	}
	wwStartStepBegin();	// the transform is the wall's own named part
	wwCellCamDump( scene );	// the eye, with or without the Cell lights row (a no-op when unset)
	wwCamStepMark( 0 );	// lane EMPTY240 R12-1: the step by call

	// Setup projection mode
	const bool shView = wwShadowViewPass( scene );	// MODULES1 R6-8: a shadow debug view: no jitter, no post chain
	wwCamStepMark( 1 );
	const bool dvView = wwDebugViewId() != 0;	// lane DEBUGVIEW1: a debug view: the same, the far cards kept, the clear black
	wwDebugViewFrame();
	wwCamStepMark( 2 );
	wwGameTaaArmJitter( !shView && !dvView );
	glProjection();
	wwGameTaaArmJitter( false );
	wwCamStepMark( 3 );

	cx->setViewTransform( scene->view, int( cfg.upAxis ), envMapRotation );
	auto &	globalUniforms = *( cx->globalUniforms );
	globalUniforms.toneMapScale = toneMapping;
	globalUniforms.brightnessScale = brightnessScale;
	globalUniforms.glowScale = ( scene->hasOption(Scene::DoGlow) ? glowScale : 0.0f );
	if ( const WwCellLighting * cl = wwCellLightsFor( scene->nifModel ) )
		globalUniforms.glowScale *= wwPhysSkyOn() ? wwPhysEmitScale()	// lane PHYSUNITS1: cd/m2 per emissive unit x G
			: cl->glowScale;	// lane MUSGI1 r5: a sunlit interior's lamp scale on the emissive surfaces
	FloatVector4	mat_amb( 0.0f );
	FloatVector4	mat_diff( 0.0f );
	FloatVector4	lightDir( 0.0f, 0.0f, 1.0f, 0.0f );
	bool	drawLightPos = false;

	if ( scene->hasVisMode(Scene::VisSilhouette) ) {
		globalUniforms.brightnessScale = 0.0f;

	} else if ( scene->hasOption(Scene::DoLighting) ) {
		// Setup light

		if ( !frontalLight ) {
			Matrix m;
			m.fromEuler( deg2rad( declination ), 0.0f, deg2rad( planarAngle ) );
			lightDir = FloatVector4::convertVector3( m.data() + 6 );
			if ( cfg.upAxis == XAxis )
				lightDir.shuffleValues( 0xD2 );
			else if ( cfg.upAxis == YAxis )
				lightDir.shuffleValues( 0xC9 );
			globalUniforms.lightSourcePosition[0] = globalUniforms.viewMatrix[0] * lightDir[0];
			globalUniforms.lightSourcePosition[0] += globalUniforms.viewMatrix[1] * lightDir[1];
			globalUniforms.lightSourcePosition[0] += globalUniforms.viewMatrix[2] * lightDir[2];

			drawLightPos = scene->hasVisMode( Scene::VisLightPos );
		} else {
			globalUniforms.lightSourcePosition[0] = FloatVector4( 0.0f, 0.0f, 1.0f, 0.0f );
		}

		mat_amb = FloatVector4( ambient );

		//                       red 0 to 1   green 0 to 1  blue -1 to 0  green -1 to 0
		const FloatVector4	a6(  2.22062011f,  0.74144780f,  1.54254896f,  5.04086054f );
		const FloatVector4	a5( -8.61531450f, -2.99683819f,  1.07328175f, 15.77713878f );
		const FloatVector4	a4( 14.04554747f,  5.24041808f, -4.19602456f, 17.63027420f );
		const FloatVector4	a3(-12.84139010f, -5.38996620f, -4.89534064f,  7.70809183f );
		const FloatVector4	a2(  7.50629512f,  3.76745881f,  0.83151672f,  1.09740388f );
		const FloatVector4	a1( -2.98006874f, -1.86500227f,  3.00010002f,  1.26401749f );
		const FloatVector4	a0( 1.0f );
		FloatVector4	c( lightColor );
		c = ( ( ( ( (c * a6 + a5) * c + a4 ) * c + a3 ) * c + a2 ) * c + a1 ) * c + a0;
		c = ( lightColor < 0.0f ? c.shuffleValues( 0x2C ) : c.shuffleValues( 0xF4 ) );
		mat_diff = c.maxValues( FloatVector4(0.0f) ).minValues( FloatVector4(1.0f) ) * brightnessL;

	} else {
		mat_amb = FloatVector4( 7.0f );
		mat_diff = FloatVector4( 0.0f );
	}

	/* Lookdev: the weather's sun (vanilla tent arc,
	 * NAM0 Sunlight, linear) and ambient replace the viewport light. Only in the
	 * Lookdev scene mode, so every other mode is untouched. */
	if ( wwLookdevActive() && scene->hasOption(Scene::DoLighting) && !scene->hasVisMode(Scene::VisSilhouette) ) {
		float	ld[3];
		float	dif[4] = { mat_diff[0], mat_diff[1], mat_diff[2], mat_diff[3] };
		float	amb[4] = { mat_amb[0], mat_amb[1], mat_amb[2], mat_amb[3] };
		wwLookdevLight( ld, dif, amb );
		lightDir = FloatVector4( ld[0], ld[1], ld[2], 0.0f );
		globalUniforms.lightSourcePosition[0] = globalUniforms.viewMatrix[0] * ld[0];
		globalUniforms.lightSourcePosition[0] += globalUniforms.viewMatrix[1] * ld[1];
		globalUniforms.lightSourcePosition[0] += globalUniforms.viewMatrix[2] * ld[2];
		mat_diff = FloatVector4( dif[0], dif[1], dif[2], dif[3] );
		mat_amb = FloatVector4( amb[0], amb[1], amb[2], amb[3] );
	}

	globalUniforms.lightSourceAmbient = mat_amb;
	globalUniforms.lightSourceDiffuse[0] = mat_diff;
	globalUniforms.glowScaleSRGB = float( std::sqrt( globalUniforms.glowScale ) );
	globalUniforms.doSkinning = std::int32_t( scene->hasOption(Scene::DoSkinning) );
	globalUniforms.sceneOptions = std::int32_t( scene->options );
	wwCamStepMark( 4 );
	cx->setGlobalUniforms();
	wwCamStepMark( 5 );

	cx->setDefaultVertexAttribs( Scene::defaultAttrMask, Scene::defaultVertexAttrs );
	wwCamStepMark( 6 );

	if ( scene->hasOption(Scene::DoMultisampling) )
		glEnable( GL_MULTISAMPLE );

	wwStartStepEnd( 2 );
	/* Lookdev: the three sun-shadow cascade maps, rendered before
	 * anything else this frame so the ground and the PBR shapes can receive.
	 * A no-op with the Shadows row off (the default): no map, no program swap. */
	{
		WwSlowStep slowStep( "cell cull frame and underwater test" );
		wwCellCullFrame();	// the last frame's culling counts, printed when they change
		wwCellCullCameraView( scene->view );	// previs culls only through this eye
		wwCellUnderwaterFrame( scene );	// the eye under water, decided before anything draws
		wwStartStepEnd( 3 );
	}
	if ( wwLookdevActive() ) {
		PassTime::Scope pt( PassTime::SunShadows );
		wwSunShadowPass( scene );
	}
	{
		WwSlowStep slowStep( "cell light flicker" );
		wwStartStepBegin();	// after the lookdev sun cascades (a pass)
		wwCellFlickerFrame( scene );	// this frame's flicker, before any pass reads the lights
	}
	{
		WwSlowStep slowStep( "cell XEMI lights" );
		wwCellXemiLightsFrame( scene );	// placed lights recoloured by their XEMI source, before the lights are read
	}
	wwStartStepEnd( 4 );
	// the cell lights' depth cubes (a no-op unless the document draws cell-lit)
	PassTime::begin( PassTime::CellShadows );
	wwCellShadowPass( scene );
	PassTime::end( PassTime::CellShadows );
	wwMainStep( "probe sky tick (the bounce follows the hour)" );	// lane PERFLOAD1 P5
	{
		WwWallPart wallPart( wwWall().cur.probe );
		PassTime::Zone wwZone( "probe sky" );
		probeSkyTick( scene, scene->nifModel, this );	// an exterior's bounce follows the weather
	}
	wwMainStep( "rtddgi cell frame (GI relight, builds, uploads)" );
	{
		WwWallPart wallPart( wwWall().cur.gi );
		PassTime::Zone wwZone( "gi frame" );
		rtddgiCellFrame( scene );	// the ray-traced GI volume builds, updates and uploads (off: nothing)
	}

	PassTime::begin( PassTime::Background );	// the sky (or background) and the ground plane
	if ( perspectiveMode ) {
		// Lookdev: the lookdev cube background replaces the (FO76+) skybox
		bool	colorBufCleared = false;
		if ( shView || dvView ) {	// MODULES1 R6-8: the sky is a flat neutral under a shadow debug view (black under a debug view)
			GLfloat pc[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
			glGetFloatv( GL_COLOR_CLEAR_VALUE, pc );
			const float g = shView ? 0.5f : 0.0f;
			glClearColor( g, g, g, 1.0f );
			glClear( GL_COLOR_BUFFER_BIT );
			glClearColor( pc[0], pc[1], pc[2], pc[3] );
			colorBufCleared = true;
		} else {
			colorBufCleared = wwLookdevActive() ? wwLookdevDrawBackground( scene ) : scene->renderer->drawSkyBox( scene );
		}
		if ( clearNeeded ) {
			glClear( colorBufCleared ? GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT
										: GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT );
		}
	}
	// Lookdev: the ground plane, before the model so the model depth-tests against it
	if ( wwLookdevActive() )
		wwLookdevDrawGround( scene );
	PassTime::end( PassTime::Background );

	if ( drawLightPos && !cleanView ) {
		glEnable( GL_DEPTH_TEST );
		glDepthMask( GL_TRUE );
		glDepthFunc( GL_LESS );

		// Scale the distance a bit
		float	s = scale() * 64.0f;
		float	l = axis + s;
		l = (l < s * 2.0f) ? axis * 1.5f : l;
		l = (l > s * 32.0f) ? axis * 0.66f : l;
		l = (l > s * 16.0f) ? axis * 0.75f : l;
		lightDir = lightDir * l;

		scene->setGLColor( FloatVector4( 1.0f ) );
		scene->setGLLineWidth( Settings::lineWidthAxes * 0.5f );
		scene->loadModelViewMatrix( viewTrans );
		scene->drawDashLine( Vector3(), Vector3( lightDir ), 30 );
		scene->drawSphereSimple( Vector3( lightDir ), axis / 10.0f, 72, 6 );
	}

#ifndef QT_NO_DEBUG
	if ( debugMode == DbgBounds ) {
		// Debug scene bounds
		glEnable( GL_DEPTH_TEST );
		glDepthMask( GL_TRUE );
		glDepthFunc( GL_LESS );
		BoundSphere bs = scene->bounds();
		bs |= BoundSphere( Vector3(), axis );
		scene->loadModelViewMatrix( viewTrans );
		scene->setGLColor( 1.0f, 1.0f, 1.0f, 0.25f );
		scene->setGLLineWidth( Settings::lineWidthAxes );
		scene->drawSphereSimple( bs.center, bs.radius, 72, 6 );
	}

	// Color Key debug
	if ( debugMode == DbgColorPicker ) {
		glDisable( GL_MULTISAMPLE );
		glDisable( GL_LINE_SMOOTH );
		glDisable( GL_DITHER );
		glEnable( GL_DEPTH_TEST );
		glDepthFunc( GL_LEQUAL );
		glClear( GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT );
		scene->selecting = ( scene->isSelModeVertex() ? 3 : 5 );
	} else {
		scene->selecting = 0;
	}
#endif

	// object mode shows the Blender-style silhouette outline for the selection,
	// so the legacy green selection wireframe is suppressed throughout object
	// mode (previously it depended on the tree selection matching, which made
	// it flicker back on after A-select-all / deselect-all)
	scene->objSelActive = !editMode;

	/* The primary's own row toggles, re-applied every frame.
	 *
	 * Writing them once in setPrimaryDisplayMode is not enough: the Scene is
	 * rebuilt whenever the primary document changes — Make Primary swaps the
	 * model in place — and a rebuilt Scene comes back with its flags at their
	 * defaults, which would silently turn a hidden document back on while its
	 * row still showed a shut eye. The workspace Scenes deliberately do NOT
	 * inherit these: workspaceSceneFor() mirrors options and visMode only, so a
	 * loaded document keeps being hidden the way loaded documents are, by
	 * leaving the render list.
	 */
	scene->hideAll = primaryHidden;
	scene->ghostAll = primaryGhosted;

	// Workspace documents rendered for real — their own materials, textures and shaders, not the flat soup the
	// preview used to be.
	QVector<Scene *> workspaceDrawScenes;
	if ( !workspaceRenderOrder.isEmpty() && !scene->selecting ) {
		for ( NifModel * wm : std::as_const( workspaceRenderOrder ) ) {
			Scene * ws = workspaceSceneFor( wm );
			if ( !ws )
				continue;
			ws->transformDirty = true;
			ws->transform( viewTrans, time );
			cleanMask.add( ws, cleanView );
			workspaceDrawScenes.append( ws );
		}
	}

	// Draw the model(s). A single Scene owns both passes internally, but doing
	// that scene-by-scene made a refractive primary copy the framebuffer before
	// Loaded NIFs behind it had been drawn. In a workspace, collect every opaque
	// node first and use one globally sorted transparent/refraction pass.
	// the obscurance first; the measure reads the obscured light, as the game's adaptation does
	/* Loaded NIFs beside a cell no longer switch the cell's passes off (obscurance, reflections, fog,
	 * the measure, HDR, TAA). A cell primary draws first with all of them, the Loaded NIFs after it into the finished
	 * frame (depth back from the HDR frame); the globally sorted pass stays for a primary that is not a cell.
	 * WW_CELL_WSGATE_RED=old: the gate as it was (every pass off while a Loaded NIF draws). */
	WW_SWITCH_STATIC( bool, wsGateOld, wwEnv( "WW_CELL_WSGATE_RED" ).trimmed() == "old" );
	const bool cellFirst = !scene->selecting && !wsGateOld && !workspaceDrawScenes.isEmpty() && wwCellLightsWanted( scene );
	const bool cellPasses = !scene->selecting && ( workspaceDrawScenes.isEmpty() || cellFirst );
	{
		static int lastWs = -1;
		const int ws = scene->selecting ? lastWs : ( workspaceDrawScenes.isEmpty() ? 0 : cellFirst ? 1 : 2 );
		if ( ws != lastWs && ( ws != 0 || lastWs > 0 ) ) {
			std::fprintf( stderr, "cell view: %d loaded NIF(s) beside the scene: %s%s\n", int( workspaceDrawScenes.size() ),
				ws == 1 ? "cell passes kept, the NIFs drawn after the cell" : ws == 2 ? "cell passes off, one sorted pass"
				: "none", wsGateOld ? " (RED=old)" : "" );
			lastWs = ws;
		}
	}
	PassTime::begin( PassTime::Obscurance );	// one bracket per pass
	const int wwGlZone = WwBl::glZoneSet( WwBl::ZoneObscurance );	// lane VKFLIGHT5: the view guard's GL draw zones
	wwCellAoPass( scene, cellPasses );
	WwBl::glZoneSet( wwGlZone );
	PassTime::end( PassTime::Obscurance );
	{
		WwWallPart wallPart( wwWall().cur.restir );
		PassTime::Zone wwZone( "restir" );
		rtddgiRestirPass( scene );	// lane RESTIRDI1: the RT quality preset's ReSTIR DI on that pass's g-buffer (Low: nothing)
	}
	{
		WwWallPart wallPart( wwWall().cur.restir );
		PassTime::Zone wwZone( "restirgi" );
		rtddgiRestirGiPass( scene );	// RTEMIS1 part 2: ReSTIR GI on the same g-buffer (the ReSTIR GI row; off: nothing)
	}
	PassTime::begin( PassTime::Water );	// lane TIMING1: the water zone (its draws in the sorted pass join it)
	wwCellOceanPass( scene, cellPasses );	// lane WATERLOOK1: the wind's waves, before any pass that draws water
	PassTime::end( PassTime::Water );
	PassTime::begin( PassTime::Reflections );
	wwCellSsrPass( scene, cellPasses );	// needs that pass's depth
	PassTime::end( PassTime::Reflections );
	PassTime::begin( PassTime::Contact );	// was inside "reflections"
	wwContactShadowPass( scene );	// the contact mask from that pass's depth (fails open without it)
	PassTime::end( PassTime::Contact );
	PassTime::begin( PassTime::Ssgi );
	wwCellSsgiPass( scene, cellPasses );	// reads that pass's scene colour
	PassTime::end( PassTime::Ssgi );
	PassTime::begin( PassTime::Air );
	wwVolAirPass( scene, cellPasses );	// the air's froxels
	PassTime::end( PassTime::Air );
	PassTime::begin( PassTime::ReflProbes );
	wwCellReflProbePass( scene, cellPasses );	// capture + relight (reads the cell setters, so after the air)
	PassTime::end( PassTime::ReflProbes );
	PassTime::begin( PassTime::Measure );
	if ( cellPasses && wwCellImageSpaceMeasureByPass( scene ) )	// else the linear frame measures it (gl/cellhdr.h)
		wwCellImageSpaceMeasurePass( scene );
	PassTime::end( PassTime::Measure );
	PassTime::begin( PassTime::UmbraDepth );
	if ( cellPasses )
		wwCellUmbraDepthPass( scene );	// the tome gate's unculled depth
	PassTime::end( PassTime::UmbraDepth );

	glDisable( GL_BLEND );
	const bool collisionOnly = Scene::collisionOnlySetting
		&& scene->hasOption( Scene::ShowCollision );
	if ( workspaceDrawScenes.isEmpty() || collisionOnly || cellFirst ) {
		// the octahedral impostor card, when one
		// is armed. Inert in every ordinary session -- see impostorpreviewtest.h.
		PassTime::begin( PassTime::Impostors );
		wwImpostorPreviewDraw( scene );
		// ... and the cards a native LOD chunk's manifest places, when the
		// person has switched that master on. Inert otherwise: it returns 0
		// without touching GL state.
		ImpostorChunk::draw( scene, ImpostorDraw::Options() );
		PassTime::end( PassTime::Impostors );
		if ( !wwImpostorPreviewSuppressScene() ) {
			// the cell's draw into one linear frame, tone-mapped once (gl/cellhdr.h)
			PassTime::begin( PassTime::Background );	// the sky through the air counts as the sky
			const bool hdr = ( workspaceDrawScenes.isEmpty() || cellFirst ) && wwCellHdrBegin( scene );
			if ( hdr )
				wwCellAoPrepassShare( scene );	// MODULES1: the obscurance's depth pre-pass under the main pass (EQUAL)
			wwLookdevSkyLinearDraw( scene, hdr );	// the sky inside the linear frame (WW_SKY_LINEAR; off: no call does anything)
			wwCellFarLodFrame( scene );	// the far sway's uniforms; no GL call while off
			if ( hdr ) {
				wwVolAirSkyDraw( scene, false );	// the sky through the air, under the scene
				wwLookdevDrawGroundCellFrame( scene );	// the booth floor (a harness pin; no GL call unset)
			}
			PassTime::end( PassTime::Background );
			wwCellFarLodArmEarly( hdr );	// MODULES1 part 27: the lit far cards draw inside, before the sorted pass
			scene->draw();	// opaque / sorted / effects timed inside (Scene::drawShapes)
			wwCellAoPrepassEnd( scene );	// MODULES1: depth func back to LEQUAL, the pre-pass census line
			wwVolAirSkyDraw( scene, true );	// the sky's air probes (gates only; no GL call otherwise)
			if ( hdr )
				rtddgiCellViewDrawLinear( scene, viewTrans );	// the Ray-traced GI probes inside the linear frame (fog, exposure)
			if ( !hdr && !shView )
				wwCloudVolLookdevFront( scene );	// clouds in front of a single NIF (its opaque depth)
			if ( hdr ) {
				PassTime::begin( PassTime::FarCards );
				PassTime::subBegin( PassTime::FarDots );	// far LOD measured (proposal only)
				wwCellFarDotsDraw( scene );	// the far bulbs, into the linear frame
				PassTime::subEnd( PassTime::FarDots );
				PassTime::subBegin( PassTime::FarCardsLit );
				if ( !wwCellFarLodDrewEarly() )	// MODULES1 part 27: here only with the red WW_CELL_FARLOD_LATE=1
					wwCellFarLodCards( scene, true, true );	// the far tree cards, lit, into the linear frame
				PassTime::subEnd( PassTime::FarCardsLit );
				PassTime::end( PassTime::FarCards );
				PassTime::begin( PassTime::Precip );
				wwCellPrecipDraw( scene );	// rain / snow from the weather, into the linear frame (row off: no GL call)
				PassTime::end( PassTime::Precip );
				wwCellLensFlareGrab( scene );	// the opaque depth for the flares' occlusion test
				PassTime::begin( PassTime::Clouds );	// the clouds' depth copy and front pass
				wwCloudVolSceneDepth( scene );	// the depth the volume clouds test against
				PassTime::end( PassTime::Clouds );
				PassTime::begin( PassTime::Underwater );
				wwCellUnderwaterPass( scene );	// the camera under water (no GL call off or above it)
				PassTime::end( PassTime::Underwater );
				{
					PassTime::Scope pt( PassTime::Post );
					wwCellPostApplyLinear( scene );	// lane POSTFX2: the depth of field + motion blur before the tone map (row WW_CELL_POST_LINEAR; inert off)
				}
				PassTime::begin( PassTime::ToneMap );
				wwCellHdrEnd( scene );
				PassTime::end( PassTime::ToneMap );
				PassTime::begin( PassTime::Clouds );
				wwCloudVolFront( scene );	// clouds in front of the scene (a ridge behind them)
				PassTime::end( PassTime::Clouds );
			}
			// the cards when the frame is not HDR (lit and toned by their own program), then the
			// census a gate reads
			PassTime::begin( PassTime::FarCards );
			if ( !shView )	// R6-8
				wwCellFarLodCards( scene, false, hdr );
			wwCellFarLodSkyCensus( scene );
			PassTime::end( PassTime::FarCards );
			// the game's temporal AA on the finished (tone-mapped) frame; inert when the row is off
			if ( workspaceDrawScenes.isEmpty() || cellFirst ) {
				// the game's depth of field + motion blur BEFORE the temporal AA, as the engine's image-space pass
				// runs them (3 HDR/tone map, 6 DoF, 10 motion blur, then 17/18 FXAA/TAA); inert when off
				PassTime::Scope pt( PassTime::Post );
				{
					PassTime::Swap taaT( PassTime::Post, PassTime::Taa );	// the AA's own vectors count as the AA
					if ( !wwGameTaaInputsRan() )	// the before-tone-map resolve ran it already
						wwTaaInputsPass( scene );	// inert unless asked for (gl/taainputs.h)
				}
				if ( !shView && !dvView )	// R6-8: no depth of field or motion blur over a shadow debug view
					wwCellPostApply( scene );
				PassTime::subBegin( PassTime::PostFlare );	// the post zone's parts
				if ( !shView && !dvView )
					wwCellLensFlareDraw( scene );	// the lights' flares, a screen pass; inert when off
				PassTime::subEnd( PassTime::PostFlare );
				if ( !shView && !dvView ) {
					PassTime::Swap taaT( PassTime::Post, PassTime::Taa );	// blits + vectors + resolve + copy-back
					wwGameTaaResolve( scene );
				}
				wwTaaInputsView( scene );	// the inputs' debug view (WW_TAAINPUTS_VIEW)
				wwCellGrassFrameEnd();	// the grass wind's clock steps once per frame
			}
			// lane VKPOST2: a tone pass no TAA crossing took lands before the workspaces, overlays and QPainter draw
			WwVkPresent::toneFlush();
			for ( Scene * ws : std::as_const( workspaceDrawScenes ) )
				ws->draw();
		}
	} else {
		NodeList secondPass;
		scene->collectShapes( secondPass );
		for ( Scene * ws : std::as_const( workspaceDrawScenes ) )
			ws->collectShapes( secondPass );

		// The primary owns the one viewport grid. Background NIF models have no
		// GLView parent, but making this explicit prevents future repeated grids.
		scene->drawGrid();
		if ( !secondPass.list().isEmpty() )
			scene->drawSelection();
		Scene::drawDeferredShapes( secondPass );

		// Collection queued effects on their owning Scene; drain each queue once.
		scene->drawShapeEffects();
		for ( Scene * ws : std::as_const( workspaceDrawScenes ) )
			ws->drawShapeEffects();

		const int wwGlZoneOv = WwBl::glZoneSet( WwBl::ZoneOverlays );
		const bool wwVkOvl = ( WwVkPresent::viewFbo() != 0 && !scene->selecting && scene->renderer && scene->renderer->globalUniforms );
		if ( wwVkOvl ) {
			WwVkPresent::edOvlBegin( &( scene->renderer->globalUniforms->projectionMatrix[0][0] ), 4.0f );
			scene->vkEdOvlActive = true;
			for ( Scene * ws : std::as_const( workspaceDrawScenes ) )
				ws->vkEdOvlActive = true;
		}
		scene->drawOverlays();
		for ( Scene * ws : std::as_const( workspaceDrawScenes ) )
			ws->drawOverlays();
		if ( wwVkOvl ) {
			scene->vkEdOvlActive = false;
			for ( Scene * ws : std::as_const( workspaceDrawScenes ) )
				ws->vkEdOvlActive = false;
			std::string ovlWhy;
			WwVkPresent::edOvlFlush( ovlWhy );
		}
		WwBl::glZoneSet( wwGlZoneOv );
		glDisable( GL_BLEND );
	}

	PassTime::begin( PassTime::Overlays );	// everything after the frame (closed by frameEnd)
	static QElapsedTimer wwOvlClock;	// lane PERFLOAD1 (P5): the overlays zone's cost split, printed for slow frames only
	wwOvlClock.start();
	WwBl::glZoneSet( WwBl::ZoneOverlays );
	const bool wwVkEdOvl = ( WwVkPresent::viewFbo() != 0 && !scene->selecting && scene->renderer && scene->renderer->globalUniforms );
	if ( wwVkEdOvl ) {
		WwVkPresent::edOvlBegin( &( scene->renderer->globalUniforms->projectionMatrix[0][0] ), 4.0f );
		scene->vkEdOvlActive = true;
	}
	paintEditorOverlays( viewTrans );
	if ( wwVkEdOvl ) {
		scene->vkEdOvlActive = false;
		std::string ovlWhy;
		WwVkPresent::edOvlFlush( ovlWhy );
	}
	WwBl::glZoneSet( wwGlZone );
	const qint64 wwOvlEditorNs = wwOvlClock.nsecsElapsed();
	//	// features/overlays: the editor overlays after the frame

	// The old GL corner axes indicator is replaced by the Blender-style
	// navigation gizmo drawn with QPainter at the end of paintGL().

	cx->stopProgram();
	cx->shrinkCache();

#ifndef QT_NO_DEBUG
	// Check for errors. glGetError is a client-server sync point — debug
	// builds only (release also compiles the message out via
	// QT_NO_DEBUG_OUTPUT, which would leave a silent per-frame stall).
	GLenum err;
	while ( ( err = glGetError() ) != GL_NO_ERROR )
		qDebug() << tr( "glview.cpp - GL ERROR (paint): " ) << getGLErrorString( int(err) );
#endif

	// 2D overlays drawn over the GL scene with QPainter: the Blender-style
	// navigation gizmo and the 3D cursor (constant screen size, like Blender)
	bool drawSnapMarker = snapIndicator && ( gizmoMode != 0 || elemTransform );
	// the Frame Timers overlay (never in a harness grab: WW_RENDER_CLEAN keeps the frame clean)
	WW_SWITCH_STATIC( bool, passTimeClean, wwEnvInt( "WW_RENDER_CLEAN" ) == 1 );
	/* the near cells load other mods than the far LOD bake shows -- said in the view, never silent.
	 * SHOTFIX1: not in a harness grab either (the log still says it): it was OPENREDS g10's 468 px "blob" */
	const QString modPickNote = ( model && !passTimeClean ) ? cellModPickViewNote( model ) : QString();
	const QStringList passTimeLines = ( passTimeClean || scene->selecting ) ? QStringList() : PassTime::overlay();
	// F3: the framerate overlay, this paint's CPU time so far (the whole frame but the 2D overlays)
	QString fpsLine;
	if ( !passTimeClean && !scene->selecting && wwFps().on ) {
		WwFpsMeter & fm = wwFps();
		if ( !fm.win.isValid() )
			fm.win.start();
		fm.frames++;
		fm.cpuMs += double( wwStream1Clock.nsecsElapsed() ) * 1.0e-6;
		wwFpsGpuMark( 1 );
		const qint64 ms = fm.win.elapsed();
		if ( ms >= 500 ) {
			fm.line = QStringLiteral( "%1 fps   %2 ms CPU   %3 ms GPU" ).arg( double( fm.frames ) * 1000.0 / double( ms ), 0, 'f', 1 )
				.arg( fm.cpuMs / double( fm.frames ), 0, 'f', 2 )
				.arg( fm.gpuN > 0 ? QString::number( fm.gpuMs / double( fm.gpuN ), 'f', 2 ) : QStringLiteral( "--" ) );
			fm.frames = 0;
			fm.cpuMs = 0.0;
			fm.gpuMs = 0.0;
			fm.gpuN = 0;
			fm.win.restart();
		}
		fpsLine = fm.line.isEmpty() ? QStringLiteral( "-- fps" ) : fm.line;
	}
	// the PRTP Debug View's room and threshold labels (empty when the view is off)
	const std::vector<WwCellVolumeLabel> volLabels = scene->selecting ? std::vector<WwCellVolumeLabel>()
		: wwCellVolumeViewLabels( scene->nifModel );
	if ( !cleanView && ( scene->hasOption( Scene::ShowAxes ) || ( model && showCursor ) || freeCamera || drawSnapMarker || boxSelectDrag || circleSelecting || knifeActive || loopCutActive || riggingWeightPaintMode || vertexPaintMode || segmentPaintMode || !modPickNote.isEmpty() || !passTimeLines.isEmpty() || !volLabels.empty() || !fpsLine.isEmpty() ) ) {
		// The scene passes (esp.
		if ( QOpenGLContext * glCtx = QOpenGLContext::currentContext() ) {
			QOpenGLFunctions * f = glCtx->functions();
			f->glDisable( GL_DEPTH_TEST );
			f->glDepthMask( GL_TRUE );
			f->glDisable( GL_BLEND );
			f->glDisable( GL_CULL_FACE );
			f->glDisable( GL_SCISSOR_TEST );
			f->glUseProgram( 0 );
			// NOTE: do NOT glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0) here - the element-buffer binding is part
			// of the currently bound VAO's state, and the renderer caches and reuses that VAO.
		}
		glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
		// lane VKFRAME1 round 10: into the view on Vulkan when it is on (WW_VKVIEW=1), else the back buffer
		QPaintDevice * painterDevice = WwVkPresent::painterTarget( this );
		QPainter painter( painterDevice );
		if ( !fpsLine.isEmpty() ) {	// F3: top left PBRM translucent HUD pill
			painter.setRenderHint( QPainter::Antialiasing, true );
			painter.setRenderHint( QPainter::TextAntialiasing, true );
			QFont f( QStringLiteral( "Segoe UI" ) );
			f.setPointSizeF( 8.5 );
			f.setWeight( QFont::Medium );
			painter.setFont( f );
			const QFontMetricsF fm( f );
			const qreal pw = fm.horizontalAdvance( fpsLine ) + 14.0;
			const QRectF pr( 8.0, 8.0, pw, 20.0 );
			painter.setPen( Qt::NoPen );
			painter.setBrush( QColor( 18, 20, 24, 155 ) );
			painter.drawRoundedRect( pr, 4.0, 4.0 );
			painter.setPen( QColor( 195, 210, 228, 215 ) );
			painter.drawText( pr, Qt::AlignCenter, fpsLine );
		}
		paintHudNotes( painter, volLabels, modPickNote, passTimeLines );	// Wave 317q: shared with the Vulkan route
		if ( model && showCursor )
			drawCursorOverlay( painter );
		if ( scene->hasOption( Scene::ShowAxes ) && !navGizmoOff )	// AIRPERF1 round 3: none in full screen
			drawNavGizmo( painter );
		if ( freeCamera && showCrosshair ) {
			// fly-mode crosshair at the exact screen centre (menu row "Crosshair", on by default)
			painter.setRenderHint( QPainter::Antialiasing, true );
			painter.setPen( QPen( QColor( 255, 255, 255, 220 ), 1.6 ) );
			QPointF c( width() * 0.5, height() * 0.5 );
			painter.drawLine( c - QPointF( 9, 0 ), c + QPointF( 9, 0 ) );
			painter.drawLine( c - QPointF( 0, 9 ), c + QPointF( 0, 9 ) );
		}
		paintHudTools( painter );	// Wave 317q: shared with the Vulkan route
		painter.end();
		WwVkPresent::painterDone( painterDevice );  // lane VKFLIGHT4: the view on Vulkan blends this overlay (no GL)

		// QPainter changes GL state behind the renderer's back (bound program, blending, scissor); reset
		// everything that would corrupt the next selection/picking render, which reuses this context.
		if ( scene->haveRenderer() )
			scene->renderer->stopProgram();
		if ( QOpenGLContext * glCtx = QOpenGLContext::currentContext() ) {
			QOpenGLFunctions * f = glCtx->functions();
			f->glActiveTexture( GL_TEXTURE0 );
		}
		glDisable( GL_BLEND );
		glDisable( GL_SCISSOR_TEST );
		glDisable( GL_STENCIL_TEST );
		glEnable( GL_DEPTH_TEST );
		glDepthMask( GL_TRUE );
	}

#if DEBUG_FRAME_TIME
	glFlush();
	glFinish();

	static float	frameTimes[8] = { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
	static unsigned int	frameTimeIndex = 0;
	auto	t = std::chrono::steady_clock::now();
	double	dt = double( std::chrono::duration_cast< std::chrono::microseconds >( t - prvTime ).count() ) / 8000.0;
	frameTimes[frameTimeIndex & 7] = float( dt );
	frameTimeIndex++;
	float	avgTime = 0.0f;
	for ( int i = 0; i < 8; i++ )
		avgTime += frameTimes[i];
	std::fprintf( stderr, "Average frame time = %.2f ms\n", avgTime );
#endif

	// TEMP DIAGNOSTIC (WW_GRID_RED): count forced-red pixels at the very end of the frame, to pair with the
	// same count taken immediately after each line draw in Scene::drawLines.
	{
		WW_SWITCH_STATIC( bool, wwRedCount, wwEnvIsSet( "WW_GRID_RED" ) );
		static int wwEndFrame = 0;
		if ( wwRedCount && wwEndFrame < 12 ) [[unlikely]] {
			wwEndFrame++;
			GLint vp[4] = { 0, 0, 0, 0 };
			glGetIntegerv( GL_VIEWPORT, vp );
			const int w = std::min( vp[2], 2048 ), h = std::min( vp[3], 2048 );
			if ( w > 0 && h > 0 ) {
				std::vector< unsigned char > px( size_t( w ) * size_t( h ) * 4 );
				glReadPixels( vp[0], vp[1], w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data() );
				size_t red = 0;
				for ( size_t i = 0; i + 3 < px.size(); i += 4 ) {
					if ( px[i] > 200 && px[i + 1] < 60 && px[i + 2] < 60 )
						red++;
				}
				QFile pf( QCoreApplication::applicationDirPath() + "/ww_grid_probe.log" );
				if ( pf.open( QIODevice::Append | QIODevice::Text ) )
					QTextStream( &pf ) << "== endFrame " << wwEndFrame
						<< " redPx=" << qulonglong( red ) << " ==\n";
			}
		}
	}

	// FIRST-FRAME CAPTURE (WW_FRAME_SHOTS=<prefix>): save the framebuffer of every paintGL from the frame that
	// first presents the document, numbered, straight out of the frame that is about to be shown.
	{
		WW_SWITCH_STATIC( QString, wwShotPrefix, wwEnvStr( "WW_FRAME_SHOTS" ) );
		WW_SWITCH_STATIC( int, wwShotMax, ( wwEnvIsSet( "WW_FRAME_SHOTS_MAX" )
			? wwEnvInt( "WW_FRAME_SHOTS_MAX" ) : 16 ) );
		static int wwShotCount = 0;
		if ( !wwShotPrefix.isEmpty() && wwFrameShotsArmed && wwShotCount < wwShotMax ) [[unlikely]] {
			wwShotCount++;
			QImage	img;
			bool	gotVk = false;
			if ( WwVkPresent::viewFbo() != 0 ) {
				std::vector<std::uint8_t> vkRgba;
				int vw = 0, vh = 0;
				std::string why;
				if ( WwVkPresent::readViewFrame( vkRgba, vw, vh, why ) && vw > 0 && vh > 0
					&& vkRgba.size() >= std::size_t( vw ) * std::size_t( vh ) * 4 ) {
					img = QImage( vkRgba.data(), vw, vh, vw * 4, QImage::Format_RGBA8888 ).copy();
					gotVk = true;
				}
			}
			if ( !gotVk ) {
				GLint	vp[4] = { 0, 0, 0, 0 };
				glGetIntegerv( GL_VIEWPORT, vp );
				const int w = vp[2], h = vp[3];
				if ( w > 0 && h > 0 ) {
					// Read back the framebuffer this frame was DRAWN into, not whatever happens to be the read
					// binding: a grab that silently read the wrong target would look like a black first frame,
					// i.e. like a defect of its own.
					GLint	prvRead = 0, drawFbo = 0;
					glGetIntegerv( GL_READ_FRAMEBUFFER_BINDING, &prvRead );
					glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &drawFbo );
					auto	fn = ( scene && scene->renderer ? scene->renderer->fn : nullptr );
					if ( fn && prvRead != drawFbo )
						fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( drawFbo ) );
					img = QImage( w, h, QImage::Format_RGBA8888 );
					glPixelStorei( GL_PACK_ALIGNMENT, 1 );
					glReadPixels( vp[0], vp[1], w, h, GL_RGBA, GL_UNSIGNED_BYTE, img.bits() );
					if ( fn && prvRead != drawFbo )
						fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( prvRead ) );
					img.mirror( false, true );	// GL's origin is bottom-left
				}
			}
			if ( !img.isNull() )
				img.save( QStringLiteral( "%1%2.png" ).arg( wwShotPrefix )
					.arg( wwShotCount, 3, 10, QLatin1Char( '0' ) ) );
		}
	}

	// drain the post-compile corrective repaints (see glview.h)
	if ( postCompileRepaints > 0 ) {
		postCompileRepaints--;
		QTimer::singleShot( 16, this, [this]() { update(); } );
	}
	// the temporal AA converges over a few still frames after the camera moves (never in a harness)
	if ( wwGameTaaWantsSettle() | wwVolAirWantsSettle() )	// and the temporal air's strata
		QTimer::singleShot( 16, this, [this]() { update(); } );
	// the game's grass waves while the weather blows (never in a harness)
	else if ( wwCellGrassWantsRepaint() )
		QTimer::singleShot( 16, this, [this]() { update(); } );
	// the fog drifts while the weather blows (never in a harness)
	else if ( wwVolAirWantsRepaint() )
		QTimer::singleShot( 16, this, [this]() { update(); } );
	// the far trees sway (never in a harness)
	else if ( wwCellFarLodWantsRepaint() )
		QTimer::singleShot( 16, this, [this]() { update(); } );
	// the land-LOD blend centre glides after a cell cross (never with its time pinned)
	else if ( wwLandLodWantsRepaint() )
		QTimer::singleShot( 16, this, [this]() { update(); } );
	// a far water sheet waited for the .lodl lookup this frame: draw again until it lands
	else if ( wwCellWaterWantsRepaint() )
		QTimer::singleShot( 16, this, [this]() { update(); } );

	const qint64 wwOvlBodyNs = wwOvlClock.nsecsElapsed();
	emit paintUpdate();
	const qint64 wwOvlAllNs = wwOvlClock.nsecsElapsed();
	if ( wwOvlAllNs >= 8000000 ) {	// 8 ms; at most one line a second
		static double wwOvlSaid = -10.0;
		static int wwOvlSlow = 0;
		wwOvlSlow++;
		const double now = PassTime::processSeconds();
		if ( now - wwOvlSaid >= 1.0 ) {
			std::fprintf( stderr, "overlays slow: t=%.1f %.1f ms = editor overlays %.1f (place mode %s) + text, meters and readbacks %.1f"
				" + inspect refresh %.1f; slow frames since the last line %d\n", now, wwOvlAllNs / 1e6, wwOvlEditorNs / 1e6,
				cellEditSession().placing ? "on" : "off", ( wwOvlBodyNs - wwOvlEditorNs ) / 1e6,
				( wwOvlAllNs - wwOvlBodyNs ) / 1e6, wwOvlSlow );
			wwOvlSaid = now;
			wwOvlSlow = 0;
		}
	}
}

void GLView::update()
{
	if ( !isExposed() ) {
		requestUpdate();
	} else {
		// work around 5 ms delay to update(); while flying, NormalEventPriority lets queued raw mouse /
		// keyboard packets coalesce cleanly before painting instead of starving input
		if ( !updatePending )
			QCoreApplication::postEvent( this, new QEvent( QEvent::UpdateRequest ),
				freeCamera ? Qt::NormalEventPriority : Qt::HighEventPriority );
		updatePending = 10;
	}
}

bool GLView::wwPaintNow()
{
	const quint64 before = wwPaintCounter;
	update();
	QCoreApplication::processEvents();
	if ( wwPaintCounter != before )
		return true;
	/* after the hour-step rows a pumped frame painted nothing (rows ran in 6.5 s instead of 15, the
	 * TAA note stayed at the first pre-roll frame): a swallowed request leaves updatePending set, so ask Qt itself */
	updatePending = 0;
	requestUpdate();
	static bool lastPainted = true;	// a window that never paints (hidden) waits 2 s once, not every pump
	QElapsedTimer t;
	t.start();
	while ( wwPaintCounter == before && t.elapsed() < ( lastPainted ? 2000 : 50 ) )
		QCoreApplication::processEvents( QEventLoop::AllEvents, 20 );
	lastPainted = wwPaintCounter != before;
	return lastPainted;
}


void GLView::resizeGL( int width, int height )
{
	wwResizeGen++;	// lane EMPTY240 R12-1
	pixelWidth = width;
	pixelHeight = height;
	if ( height > 0 )
		aspect = GLdouble(width) / GLdouble(height);

	if ( vkPureMode || !isValid() )
		return;
	auto	prvContext = pushGLContext();

	if ( !scene->renderer ) [[unlikely]]
		glViewport( 0, 0, width, height );
	else
		scene->renderer->setViewport( 0, 0, width, height );

	glDisable( GL_FRAMEBUFFER_SRGB );
	glClearColor( cfg.background.red(), cfg.background.green(), cfg.background.blue(), cfg.background.alpha() );

	popGLContext( prvContext );
}

void GLView::resizeEvent( QResizeEvent * e )
{
	QWindow::resizeEvent( e );
	double	p = devicePixelRatioF();
	resizeGL( int( p * e->size().width() + 0.5 ), int( p * e->size().height() + 0.5 ) );
	if ( freeCamera && flyGrab && flyClipped )
		updateFlyClipCursor( true );
	if ( isExposed() )
		requestUpdate();
}

void GLView::setFrontalLight( bool frontal )
{
	frontalLight = frontal;
	update();
}

static float convertBrightnessValue( int value )
{
	if ( value < 720 ) {
		// lower half of the slider range: sRGB curve from 0.0 to 1.0
		if ( value < 1 )
			return 0.0f;
		if ( value <= 29 )
			return float(value) / (720.0f * 12.92f);
		return float(std::pow((float(value) + 39.6f) / 759.6f, 2.4f));
	}
	// upper half of the slider range: exponential from 1.0 to 16.0
	if ( value == 720 )
		return 1.0f;
	if ( value >= 1440 )
		return 16.0f;
	return float(std::exp2(float(value - 720) / 180.0f));
}

void GLView::setBrightness( int value )
{
	brightnessScale = convertBrightnessValue( value );
	update();
}

void GLView::setLightLevel( int value )
{
	brightnessL = convertBrightnessValue( value );
	update();
}

void GLView::setLightColor( int value )
{
	lightColor = float( value ) / 720.0f - 1.0f;
	lightColor = lightColor * float( std::sqrt(std::fabs(lightColor)) );
	// color temperature = 6548.04 * exp(lightColor * 2.0401036)
	update();
}

void GLView::setToneMapping( int value )
{
	toneMapping = float( std::pow( 4.22978723f, float( value - 1440 ) / 720.0f ) );
	update();
}

void GLView::setAmbient( int value )
{
	ambient = convertBrightnessValue( value );
	update();
}

void GLView::setEnvMapRotation( int angle )
{
	envMapRotation = float( angle ) * 0.25f;	// Divide by 4 because sliders are -720 <-> 720
	update();
}

void GLView::setGlowScale( int value )
{
	glowScale = convertBrightnessValue( value );
	update();
}

void GLView::setDebugMode( DebugMode mode )
{
	debugMode = mode;
}

void GLView::setVisMode( Scene::VisMode mode, bool checked )
{
	if ( checked ) {
		scene->visMode |= mode;
	} else {
		if ( mode & scene->visMode & Scene::VisSilhouette ) {
			if ( !vkPureMode && glCtx ) {
				auto	prvContext = pushGLContext();
				glClearColor( cfg.background.red(), cfg.background.green(), cfg.background.blue(), cfg.background.alpha() );
				popGLContext( prvContext );
			}
		}
		scene->visMode &= ~mode;
	}

	update();
}

typedef void (Scene::* DrawFunc)( void );

static int indexAt(
	NifModel * model, Scene * scene, QList<DrawFunc> drawFunc, const QPointF & pos, int & furn, bool shiftModifier )
{
	// Color Key O(1) selection
	//	Open GL 3.0 says glRenderMode is deprecated
	//	ATI OpenGL API implementation of GL_SELECT corrupts NifSkope memory
	//
	// Create FBO for sharp edges and no shading.
	// Texturing, blending, dithering, lighting and smooth shading should be disabled.
	// The FBO can be used for the drawing operations to keep the drawing operations invisible to the user.

	auto	context = scene->renderer;
	std::int32_t	viewport[4];
	context->getViewport().convertToInt32( viewport );

	// Create new FBO with multisampling disabled
	QOpenGLFramebufferObjectFormat fboFmt;
	fboFmt.setTextureTarget( GL_TEXTURE_2D );
	fboFmt.setInternalTextureFormat( GL_RGBA8 );
	fboFmt.setAttachment( QOpenGLFramebufferObject::Attachment::CombinedDepthStencil );

	QOpenGLFramebufferObject fbo( viewport[2], viewport[3], fboFmt );
	fbo.bind();

	float	savedClearColor[4];
	glGetFloatv( GL_COLOR_CLEAR_VALUE, savedClearColor );

	glDisable( GL_MULTISAMPLE );
	glDisable( GL_LINE_SMOOTH );
	glDisable( GL_POLYGON_SMOOTH );
	glDisable( GL_BLEND );
	glDisable( GL_DITHER );
	glEnable( GL_DEPTH_TEST );
	glDepthMask( GL_TRUE );
	glDepthFunc( GL_LEQUAL );
	glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
	glClearColor( 0.0f, 0.0f, 0.0f, 0.0f );
	glClear( GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT );

	context->setGlobalUniforms();
	context->setDefaultVertexAttribs( Scene::defaultAttrMask, Scene::defaultVertexAttrs );

	// Rasterize the scene
	int	selectionFlags = int( Scene::SelObject );
	if ( scene->isSelModeVertex() )
		selectionFlags |= int( Scene::SelVertex );
	else if ( shiftModifier )
		selectionFlags |= int( Scene::SelTriangle );
	scene->selecting = (unsigned char) selectionFlags;
	for ( DrawFunc df : drawFunc ) {
		(scene->*df)();
	}
	scene->selecting = 0;

	context->stopProgram();
	context->shrinkCache();

	glClearColor( savedClearColor[0], savedClearColor[1], savedClearColor[2], savedClearColor[3] );
	glEnable( GL_DITHER );
	glEnable( GL_MULTISAMPLE );

	fbo.release();

	QImage img( fbo.toImage() );
	// disable premultiplied alpha
	img.reinterpretAsFormat( QImage::Format_ARGB32 );
	std::uint32_t pixel = std::uint32_t( img.pixel( pos.toPoint() ) );

#ifndef QT_NO_DEBUG
	img.save( "fbo.png" );
#endif

	// Convert BGRA to RGBA
	pixel = ( pixel & 0xFF00FF00U ) | ( ( pixel & 0xFFU ) << 16 ) | ( ( pixel >> 16 ) & 0xFFU );

	// Decode:
	// R = (id & 0x000000FF) >> 0
	// G = (id & 0x0000FF00) >> 8
	// B = (id & 0x00FF0000) >> 16
	// A = (id & 0xFF000000) >> 24

	int choose = getIDFromColorKey( pixel );

	// Pick BSFurnitureMarker
	if ( choose > 0 && selectionFlags == int( Scene::SelObject ) ) {
		int b = choose & 0x0ffff;
		int p = ( choose >> 16 ) & 0x0ffff;
		auto furnBlock = model->getBlockIndex( b, "BSFurnitureMarker" );

		if ( furnBlock.isValid() && model->getIndex( model->getIndex( furnBlock, "Positions" ), p ).isValid() ) {
			furn = p;
			choose = b;
		}
	}

	//qDebug() << "Key:" << a << " R" << pixel.red() << " G" << pixel.green() << " B" << pixel.blue();
	return choose;
}

QModelIndex GLView::indexAt( const QPointF & pos, bool shiftModifier )
{
	if ( !( model && isValid() && isVisible() && height() && ( scene->renderer || ( vkPureMode && !glCtx ) ) ) )
		return QModelIndex();

	QList<DrawFunc> df;

	if ( scene->hasOption(Scene::ShowCollision) )
		df << &Scene::drawHavok;

	if ( scene->hasOption(Scene::ShowNodes) )
		df << &Scene::drawNodes;

	if ( scene->hasOption(Scene::ShowMarkers) )
		df << &Scene::drawFurn;

	df << &Scene::drawShapes;

	QOpenGLContext * prvContext = vkPureMode ? nullptr : pushGLContext();

	// The pick render is its own render of the same scene, and it is what heals
	// the line path, so it is worth capturing on its own.
	const bool wwRdcPick = rdcArmed();
	if ( wwRdcPick ) [[unlikely]]
		rdcBeginFrame( QStringLiteral( "pick" ) );
	struct WwRdcPickEnd
	{
		bool on;
		~WwRdcPickEnd() { if ( on ) rdcEndFrame(); }
	} wwRdcPickEnd{ wwRdcPick };

	double	p = devicePixelRatioF();
	int	wp = pixelWidth > 0 ? pixelWidth : std::max( int( p * width() + 0.5 ), 1 );
	int	hp = pixelHeight > 0 ? pixelHeight : std::max( int( p * height() + 0.5 ), 1 );
	QPointF	posScaled( pos );
	posScaled *= p;

	const bool allowTriMode = shiftModifier && ( !model || model->getBlockCount() <= 0x8000 );
	int choose = -1, furn = -1;
	bool vkPicked = false;
	if ( vkPureMode && !glCtx ) {
		// Wave 151B: pure-Vulkan zero-GL picking with full Cell View filters + cursor-ray bounds cull
		if ( hp > 0 )
			aspect = GLdouble( wp ) / GLdouble( hp );
		const bool isPersp = ( perspectiveMode || view == ViewWalk || wwPathActive );
		const double fovDeg = wwPathActive ? double( wwPathFov ) : double( cfg.fov / Zoom );
		const Matrix4 projMat = wwComputePureProjection( scene, axis, scale(), isPersp, fovDeg, Zoom, Dist, aspect );
		std::string pickWhy;
		const int px = int( posScaled.x() + 0.5 );
		const int py = int( posScaled.y() + 0.5 );
		if ( WwVkPresent::pickBegin( wp, hp, px, py, pickWhy ) ) {
			const bool selVert = scene->isSelModeVertex();
			const bool showMarkers = scene->hasOption( Scene::ShowMarkers );
			const bool fakeAirHidden = wwFakeAirHidden();
			const float ndcX = 2.0f * ( float( px ) + 0.5f ) / float( std::max( wp, 1 ) ) - 1.0f;
			const float ndcY = 1.0f - 2.0f * ( float( py ) + 0.5f ) / float( std::max( hp, 1 ) );
			const float padX = 24.0f / float( std::max( wp, 1 ) );
			const float padY = 24.0f / float( std::max( hp, 1 ) );
			const float * pmData = projMat.data();
			const float p00 = std::fabs( pmData[0] );
			const float p11 = std::fabs( pmData[5] );
			std::vector<std::uint32_t> cullRanges;
			auto sphereHitsCursor = [&]( const Shape * sh ) -> bool {
				const BoundSphere bs = sh->bounds();
				if ( bs.radius <= 0.0f || !std::isfinite( bs.radius ) )
					return true;
				const Transform vt = sh->viewTrans();
				const Vector3 vc = vt * bs.center;
				const float rView = bs.radius * std::fabs( vt.scale ) * 1.05f;
				const float cx = pmData[0] * vc[0] + pmData[4] * vc[1] + pmData[8] * vc[2] + pmData[12];
				const float cy = pmData[1] * vc[0] + pmData[5] * vc[1] + pmData[9] * vc[2] + pmData[13];
				const float cw = pmData[3] * vc[0] + pmData[7] * vc[1] + pmData[11] * vc[2] + pmData[15];
				if ( !std::isfinite( cw ) || cw <= rView * 1.5f )
					return true;
				const float invW = 1.0f / cw;
				const float denom = std::max( cw - rView, 1e-4f );
				const float rx = ( p00 * rView ) / denom + padX;
				const float ry = ( p11 * rView ) / denom + padY;
				return std::fabs( ndcX - cx * invW ) <= rx && std::fabs( ndcY - cy * invW ) <= ry;
			};
			auto submitShape = [&]( const Shape * sh ) {
				if ( !sh || sh->isHidden() || sh->verts.isEmpty() )
					return;
				const QString & nm = sh->getName();
				if ( !showMarkers && nm.contains( QLatin1StringView( "EditorMarker" ) ) )
					return;
				if ( fakeAirHidden && nm.contains( QLatin1StringView( "FakeAir " ) ) )
					return;
				if ( nm.startsWith( QLatin1StringView( "FarLOD " ) ) && LodPreview::ringHides( nm ) )
					return;
				if ( wwCellWaterHeld( scene, sh->id() ) )
					return;
				cullRanges.clear();
				if ( wwCellCullCamera( scene, const_cast<Shape *>( sh ), sh->id(), std::int64_t( sh->triangles.size() ), cullRanges ) && cullRanges.empty() )
					return;
				if ( !sphereHitsCursor( sh ) )
					return;
				const Matrix4 mvp = projMat * sh->viewTrans().toMatrix4();
				WwVkPresent::PickMesh pm;
				pm.verts = reinterpret_cast<const float *>( sh->verts.constData() );
				pm.vertCount = std::size_t( sh->verts.size() );
				std::memcpy( pm.mvp, mvp.data(), sizeof( float ) * 16 );
				if ( selVert ) {
					const int si = scene->shapes.indexOf( const_cast<Shape *>( sh ) );
					if ( si < 0 || si > 0xFFFF )
						return;
					pm.points = true;
					pm.triMode = true;
					pm.pointSize = 6.0f;
					pm.baseId = ( std::uint32_t( si ) << 16 );
					WwVkPresent::pickDraw( pm );
				} else if ( !sh->triangles.isEmpty() ) {
					pm.idx = reinterpret_cast<const std::uint16_t *>( sh->triangles.constData() );
					pm.indexCount = std::size_t( sh->triangles.size() ) * 3;
					pm.baseId = std::uint32_t( sh->id() );
					pm.triMode = allowTriMode && sh->id() >= 0 && sh->id() <= 0x7FFF;
					WwVkPresent::pickDraw( pm );
				}
			};
			if ( !scene->roots.list().isEmpty() ) {
				auto walkPick = [&]( auto && self, const Node * node ) -> void {
					if ( !node || node->isHidden() )
						return;
					if ( const auto * sh = dynamic_cast<const Shape *>( node ) ) {
						submitShape( sh );
						return;
					}
					for ( const Node * child : node->getChildren().list() )
						self( self, child );
				};
				for ( const Node * root : scene->roots.list() )
					walkPick( walkPick, root );
			} else {
				for ( const Shape * sh : scene->shapes )
					submitShape( sh );
			}
			if ( scene->hasOption( Scene::ShowNodes ) && !selVert ) {
				for ( const Node * nd : scene->nodes.list() ) {
					if ( !nd || nd->isHidden() || nd->id() < 0 )
						continue;
					const Matrix4 mvp = projMat * nd->viewTrans().toMatrix4();
					const float zeroPt[3] = { 0.0f, 0.0f, 0.0f };
					WwVkPresent::PickMesh pm;
					pm.verts = zeroPt;
					pm.vertCount = 1;
					std::memcpy( pm.mvp, mvp.data(), sizeof( float ) * 16 );
					pm.baseId = std::uint32_t( nd->id() );
					pm.points = true;
					pm.pointSize = 8.0f;
					WwVkPresent::pickDraw( pm );
				}
			}
			std::int32_t vkOut = -1;
			if ( WwVkPresent::pickFinish( vkOut, pickWhy ) ) {
				choose = int( vkOut );
				vkPicked = true;
			}
		}
		if ( !vkPicked && !pickWhy.empty() )
			std::fprintf( stderr, "vk pure pick failed: %s\n", pickWhy.c_str() );
	} else {
		if ( !scene->renderer ) {
			popGLContext( prvContext );
			return QModelIndex();
		}
		scene->renderer->setViewport( 0, 0, wp, hp );
		glProjection( int( posScaled.x() + 0.5 ), int( posScaled.y() + 0.5 ) );
		if ( WwVkPresent::viewFbo() != 0 && !wwRdcPick && scene->renderer && scene->renderer->globalUniforms
			&& !scene->hasOption( Scene::ShowCollision ) && !scene->hasOption( Scene::ShowMarkers ) ) {
			std::string pickWhy;
			const int px = int( posScaled.x() + 0.5 );
			const int py = int( posScaled.y() + 0.5 );
			if ( WwVkPresent::pickBegin( wp, hp, px, py, pickWhy ) ) {
				Matrix4 projMat;
				std::memcpy( const_cast<float *>( projMat.data() ), &( scene->renderer->globalUniforms->projectionMatrix[0][0] ), sizeof( float ) * 16 );
				const bool selVert = scene->isSelModeVertex();
				for ( int si = 0; si < scene->shapes.size(); si++ ) {
					const Shape * sh = scene->shapes[si];
					if ( !sh || sh->isHidden() || sh->verts.isEmpty() )
						continue;
					const Matrix4 mvp = projMat * sh->viewTrans().toMatrix4();
					WwVkPresent::PickMesh pm;
					pm.verts = reinterpret_cast<const float *>( sh->verts.constData() );
					pm.vertCount = std::size_t( sh->verts.size() );
					std::memcpy( pm.mvp, mvp.data(), sizeof( float ) * 16 );
					if ( selVert ) {
						pm.points = true;
						pm.triMode = true;
						pm.pointSize = 6.0f;
						pm.baseId = ( std::uint32_t( si ) << 16 );
						WwVkPresent::pickDraw( pm );
					} else if ( !sh->triangles.isEmpty() ) {
						pm.idx = reinterpret_cast<const std::uint16_t *>( sh->triangles.constData() );
						pm.indexCount = std::size_t( sh->triangles.size() ) * 3;
						pm.baseId = std::uint32_t( sh->id() );
						pm.triMode = shiftModifier;
						WwVkPresent::pickDraw( pm );
					}
				}
				if ( scene->hasOption( Scene::ShowNodes ) && !selVert ) {
					for ( const Node * nd : scene->nodes.list() ) {
						if ( !nd || nd->isHidden() || nd->id() < 0 )
							continue;
						const Matrix4 mvp = projMat * nd->viewTrans().toMatrix4();
						const float zeroPt[3] = { 0.0f, 0.0f, 0.0f };
						WwVkPresent::PickMesh pm;
						pm.verts = zeroPt;
						pm.vertCount = 1;
						std::memcpy( pm.mvp, mvp.data(), sizeof( float ) * 16 );
						pm.baseId = std::uint32_t( nd->id() );
						pm.points = true;
						pm.pointSize = 8.0f;
						WwVkPresent::pickDraw( pm );
					}
				}
				std::int32_t vkOut = -1;
				if ( WwVkPresent::pickFinish( vkOut, pickWhy ) ) {
					choose = int( vkOut );
					vkPicked = true;
				}
			}
			if ( !vkPicked && !pickWhy.empty() )
				std::fprintf( stderr, "vk pick fallback to GL: %s\n", pickWhy.c_str() );
		}
		if ( !vkPicked )
			choose = ::indexAt( model, scene, df, posScaled, /*out*/ furn, shiftModifier );
	}

	if ( !vkPureMode )
		popGLContext( prvContext );

	QModelIndex chooseIndex;

	if ( scene->isSelModeVertex() ) {
		// Vertex
		int block = ( choose >> 16 ) & 0xFFFF;
		int vert = choose & 0xFFFF;

		auto shape = scene->shapes.value( block );
		if ( shape )
			chooseIndex = shape->vertexAt( vert );
	} else if ( choose >= 0 ) {
		// Block Index
		const bool decodeTri = vkPicked ? allowTriMode : shiftModifier;
		chooseIndex = model->getBlockIndex( !decodeTri ? choose : ( choose & 0x7FFF ) );
		if ( decodeTri ) {
			// Triangle
			if ( auto node = scene->getNode( scene->nifModel, chooseIndex ); node ) {
				if ( auto shape = dynamic_cast< Shape * >( node ); shape ) {
					auto	triangleIndex = shape->triangleAt( int( (unsigned int) choose >> 15 ) );
					if ( triangleIndex.isValid() )
						chooseIndex = triangleIndex;
				}
			}
		} else if ( furn != -1 ) {
			// Furniture Row @ Block Index
			chooseIndex = model->getIndex( model->getIndex( chooseIndex, "Positions" ), furn );
		}
	}

	return chooseIndex;
}

void GLView::center()
{
	doCenter = true;
	update();
}

void GLView::move( float x, float y, float z )
{
	Pos += Matrix::euler( deg2rad(Rot[0]), deg2rad(Rot[1]), deg2rad(Rot[2]) ).inverted() * Vector3( x, y, z );
	updateViewpoint();
	update();
}

void GLView::rotate( float x, float y, float z )
{
	// Blender's default Auto Perspective behaviour: orbiting away from an axis-aligned orthographic view
	// returns to perspective.
	if ( !perspectiveMode && view != ViewWalk )
		setProjection( true );

	// orbit around the selection (Blender preference): keep the selection
	// center fixed in view space while the rotation changes
	Matrix R1;
	bool orbitFix = false;
	Vector3 orbitC;
	if ( orbitSelection && model && scene && view != ViewWalk && !freeCamera ) {
		int n = 0;
		const QSet<int> & sel = editMode ? editShapeBlocks : objSelection;
		for ( int b : sel ) {
			Node * nd = scene->getNode( model, model->getBlockIndex( b ) );
			if ( nd ) {
				orbitC += nd->worldTrans().translation;
				n++;
			}
		}
		if ( n ) {
			orbitC = orbitC / float( n );
			R1.fromEuler( deg2rad( Rot[0] ), deg2rad( Rot[1] ), deg2rad( Rot[2] ) );
			orbitFix = true;
		}
	}

	FloatVector4	tmp( x, y, z, 0.0f );
	tmp += FloatVector4::convertVector3( &(Rot[0]) );
	( tmp - ( tmp / 360.0f ).roundValues() * 360.0f ).convertToVector3( &(Rot[0]) );	// wrap to -180.0 to 180.0

	if ( orbitFix ) {
		// view(w) = R * ( w + Pos ); solve Pos' so the center stays put
		Matrix R2;
		R2.fromEuler( deg2rad( Rot[0] ), deg2rad( Rot[1] ), deg2rad( Rot[2] ) );
		Pos = R2.inverted() * ( R1 * ( orbitC + Pos ) ) - orbitC;
	}

	updateViewpoint();
	update();
}

void GLView::rotateLight( float x, float z )
{
	declination += x;
	planarAngle -= z;
	declination -= float( roundFloat( declination / 360.0f ) ) * 360.0f;		// wrap to -180.0 to 180.0
	planarAngle -= float( roundFloat( planarAngle / 360.0f ) ) * 360.0f;
	lightVisTimer->start( lightVisTimeout );
	setVisMode( Scene::VisLightPos, true );
}

void GLView::setCenter()
{
	Node * node = scene->getNode( model, scene->currentBlock );

	if ( node ) {
		// Center on selected node
		BoundSphere bs = node->bounds();

		if ( bs.radius > 0 ) {
			Dist = bs.radius * 1.2;
		}

		this->setPosition( -bs.center );
	} else {
		// Center on entire mesh
		BoundSphere bs = scene->bounds();

		if ( bs.radius < scale() )
			bs.radius = 1024.0 * scale();

		Dist = bs.radius * 1.2;
		Zoom = 1.0;

		Pos = -bs.center;
	}
}

void GLView::frameSelected()
{
	// Blender Numpad-.: center + zoom the camera on the selection; with no
	// selection, frame the whole model like Center does
	if ( !model || !scene ) {
		center();
		return;
	}
	Vector3 lo, hi;
	bool have = false;
	auto grow = [&]( const Vector3 & p ) {
		if ( !have ) {
			lo = hi = p;
			have = true;
			return;
		}
		for ( int i = 0; i < 3; i++ ) {
			lo[i] = std::min( lo[i], p[i] );
			hi[i] = std::max( hi[i], p[i] );
		}
	};
	if ( editMode && !pickedElems.isEmpty() ) {
		for ( const PickedElement & pe : pickedElems ) {
			grow( pe.wA );
			if ( pe.type >= 2 )
				grow( pe.wB );
			if ( pe.type == 3 )
				grow( pe.wC );
		}
	} else if ( !editMode && !objSelection.isEmpty() ) {
		for ( Shape * s : scene->shapes ) {
			if ( !s || !objSelection.contains( s->id() ) )
				continue;
			Transform wt = shapeRenderTrans( s );
			if ( s->verts.isEmpty() ) {
				grow( wt * Vector3() );
			} else {
				for ( const Vector3 & v : s->verts )
					grow( wt * v );
			}
		}
	}
	// A BONE IS NOT A SHAPE:
	// objSelection can hold bone NODES -- a click in Pose Mode, or on the Overlays armature, puts one there --
	// and scene->shapes has nothing with that id, so Frame Selected fell through to center() and framed the
	// whole model.
	if ( !have && !editMode && !objSelection.isEmpty() && scene ) {
		const float cap = ( skeletonOverlay ? skelOverlaySize : poseBoneSize ) * 2.0f;
		const QVector<int> & drawnSet = skelOverlayArmList.isEmpty() ? poseBones : skelOverlayArmList;
		for ( int b : objSelection ) {
			Node * bn = scene->findNode( model, model->getBlockIndex( b ) );
			if ( !bn )
				continue;
			grow( bn->worldTrans().translation );
			grow( boneTailIn( b, drawnSet, cap ) );
		}
		if ( have ) {
			// A single bone is a point or a very short segment; pad it so the
			// camera does not end up inside the rig.
			const Vector3 l2 = lo, h2 = hi;
			const Vector3 pad( cap, cap, cap );
			grow( l2 - pad );
			grow( h2 + pad );
		}
	}
	if ( !have ) {
		center();
		return;
	}
	Vector3 c = ( lo + hi ) * 0.5f;
	float radius = ( hi - c ).length();
	Pos = -c;
	Dist = std::max( radius * 1.2f, 0.5f );
	Zoom = 1.0;
	update();
}

void GLView::frameAll()
{
	if ( !scene )
		return;
	BoundSphere bs = scene->bounds();
	if ( bs.radius < scale() )
		bs.radius = 1024.0f * scale();
	Pos = -bs.center;
	Dist = bs.radius * 1.2f;
	Zoom = 1.0;
	update();
}

bool GLView::handleBlenderNumpad( int key, Qt::KeyboardModifiers modifiers, bool trigger )
{
	const Qt::KeyboardModifiers commandMods = modifiers
		& ( Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier );
	const bool keypad = modifiers.testFlag( Qt::KeypadModifier );

	// Home is part of Blender's view-navigation set even though it is not on
	// every compact numpad.
	if ( !keypad ) {
		if ( key != Qt::Key_Home || commandMods != Qt::NoModifier )
			return false;
		if ( trigger )
			frameAll();
		return true;
	}

	const bool ctrl = commandMods.testFlag( Qt::ControlModifier );
	const bool shift = commandMods.testFlag( Qt::ShiftModifier );
	const bool alt = commandMods.testFlag( Qt::AltModifier );
	if ( alt )
		return false; // Ctrl+Alt+Num0 remains reserved for future active-camera support.

	auto setAxisView = [this, trigger]( ViewState state ) {
		if ( trigger ) {
			setProjection( false );
			setOrientation( state, false );
		}
	};
	auto orbit = [this, trigger]( float pitch, float yaw ) {
		if ( trigger ) {
			view = ViewUser;
			rotate( pitch, 0.0f, yaw );
		}
	};
	auto pan = [this, trigger]( float x, float y ) {
		if ( trigger ) {
			const float step = std::max( float( Dist / Zoom ) * 0.10f, scale() );
			move( x * step, y * step, 0.0f );
		}
	};

	switch ( key ) {
	case Qt::Key_1:
		if ( shift ) return false;
		setAxisView( ctrl ? ViewBack : ViewFront );
		return true;
	case Qt::Key_3:
		if ( shift ) return false;
		setAxisView( ctrl ? ViewLeft : ViewRight );
		return true;
	case Qt::Key_7:
		if ( shift ) return false;
		setAxisView( ctrl ? ViewBottom : ViewTop );
		return true;
	case Qt::Key_2:
		if ( ctrl ) return false;
		if ( shift ) pan( 0.0f, 1.0f ); else orbit( 15.0f, 0.0f );
		return true;
	case Qt::Key_4:
		if ( ctrl ) return false;
		if ( shift ) pan( 1.0f, 0.0f ); else orbit( 0.0f, -15.0f );
		return true;
	case Qt::Key_6:
		if ( ctrl ) return false;
		if ( shift ) pan( -1.0f, 0.0f ); else orbit( 0.0f, 15.0f );
		return true;
	case Qt::Key_8:
		if ( ctrl ) return false;
		if ( shift ) pan( 0.0f, -1.0f ); else orbit( -15.0f, 0.0f );
		return true;
	case Qt::Key_5:
		if ( commandMods != Qt::NoModifier ) return false;
		if ( trigger ) setProjection( !perspectiveMode );
		return true;
	case Qt::Key_9:
		if ( commandMods != Qt::NoModifier ) return false;
		if ( trigger ) flipOrientation();
		return true;
	case Qt::Key_Plus:
		if ( commandMods != Qt::NoModifier ) return false;
		if ( trigger ) setZoom( float( Zoom ) * 1.2f );
		return true;
	case Qt::Key_Minus:
		if ( commandMods != Qt::NoModifier ) return false;
		if ( trigger ) setZoom( float( Zoom ) / 1.2f );
		return true;
	case Qt::Key_Period:
	case Qt::Key_Comma:
		if ( commandMods != Qt::NoModifier ) return false;
		if ( trigger ) frameSelected();
		return true;
	case Qt::Key_Slash:
		if ( commandMods != Qt::NoModifier ) return false;
		if ( trigger ) {
			const bool isolated = editMode ? !editHiddenTris.isEmpty()
				: ( scene && ( !scene->hiddenNodes.isEmpty() || scene->soloNode >= 0 ) );
			if ( isolated ) restoreAllVisibility(); else isolateSelected();
		}
		return true;
	default:
		break;
	}
	return false;
}

void GLView::setDistance( float x )
{
	Dist = x;
	update();
}

void GLView::setPosition( float x, float y, float z )
{
	Pos = { x, y, z };
	update();
}

void GLView::setPosition( const Vector3 & v )
{
	Pos = v;
	update();
}

void GLView::setProjection( bool isPersp )
{
	if ( perspectiveMode == isPersp )
		return;
	perspectiveMode = isPersp;
	update();
	emit projectionChanged( perspectiveMode );
}

void GLView::setRotation( float x, float y, float z )
{
	Rot = { x, y, z };
	update();
}

void GLView::setZoom( float z )
{
	Zoom = std::min< float >( std::max< float >( z, ZOOM_MIN ), ZOOM_MAX );

	update();
}


/* ---------------------------------------------------------------------------
 *  THE PINNED CAMERA (WW_RENDER_CENTER / _DIST / _VIEW / _FOV / _ORTHO)
 *
 *  The design note, and the measurement that forced it, is on
 *  GLView::WwCameraPin in glview.h. In one line: center() only QUEUES the
 *  auto-fit, so every explicit camera set by the render hook was overwritten
 *  by the next paintGL -- which is why WW_RENDER_CENTER produced
 *  byte-identical pictures and WW_RENDER_DIST produced an inverse-SQUARE
 *  scale instead of an inverse one.
 * ------------------------------------------------------------------------- */

GLView::WwCameraPin GLView::wwCameraPinFromEnvironment()
{
	WwCameraPin	pin;
	QStringList	arms;

	const QString ctr = wwEnvStr( "WW_RENDER_CENTER" );
	if ( !ctr.isEmpty() ) {
		const QStringList parts = ctr.split( QChar( ',' ) );
		if ( parts.size() == 3 ) {
			bool okx = false, oky = false, okz = false;
			const float x = parts.at( 0 ).trimmed().toFloat( &okx );
			const float y = parts.at( 1 ).trimmed().toFloat( &oky );
			const float z = parts.at( 2 ).trimmed().toFloat( &okz );
			if ( okx && oky && okz ) {
				pin.center = Vector3( x, y, z );
				pin.haveCenter = true;
				arms << QStringLiteral( "center" );
			}
		}
		if ( !pin.haveCenter )
			arms << QStringLiteral( "refused-WW_RENDER_CENTER-not-x,y,z" );
	}

	// WW_RENDER_DIST is the EYE's distance to the look-at point, in world units.
	const QString dst = wwEnvStr( "WW_RENDER_DIST" );
	if ( !dst.isEmpty() ) {
		bool ok = false;
		const float d = dst.toFloat( &ok );
		if ( ok && d > 0.0f ) {
			pin.dist = d;
			pin.haveDist = true;
			arms << QStringLiteral( "dist" );
		} else {
			arms << QStringLiteral( "refused-WW_RENDER_DIST-not-positive" );
		}
	}

	const QString fv = wwEnvStr( "WW_RENDER_FOV" );
	if ( !fv.isEmpty() ) {
		bool ok = false;
		const float f = fv.toFloat( &ok );
		if ( ok && f > 0.5f && f < 179.0f ) {
			pin.fov = f;
			pin.haveFov = true;
			arms << QStringLiteral( "fov" );
		} else {
			arms << QStringLiteral( "refused-WW_RENDER_FOV-outside-0.5..179" );
		}
	}

	// WW_RENDER_ORTHO=<half-width in world units>: the metric arm.
	const QString ort = wwEnvStr( "WW_RENDER_ORTHO" );
	if ( !ort.isEmpty() ) {
		bool ok = false;
		const float w = ort.toFloat( &ok );
		if ( ok && w > 0.0f ) {
			pin.orthoHalfWidth = w;
			pin.haveOrtho = true;
			arms << QStringLiteral( "ortho" );
		} else {
			arms << QStringLiteral( "refused-WW_RENDER_ORTHO-not-positive" );
		}
	}
	if ( pin.haveOrtho && pin.haveFov ) {
		pin.haveFov = false;
		arms << QStringLiteral( "refused-WW_RENDER_FOV-ortho-has-no-fov" );
	}

	pin.active = pin.haveCenter || pin.haveDist || pin.haveFov || pin.haveOrtho;

	/* The view joins the pin only when something else already pinned the
	 * camera. A WW_RENDER_VIEW-only capture stays on the old auto-fit path, so
	 * every picture taken that way keeps its framing. */
	if ( pin.active ) {
		if ( wwEnvIsSet( "WW_RENDER_VIEW" ) ) {
			int v = wwEnvInt( "WW_RENDER_VIEW" );
			if ( v < 0 ) {
				arms << QStringLiteral( "view-kept" );
			} else if ( v == int( ViewWalk ) ) {
				// ViewWalk drops the eye offset in viewTransform(), so a
				// distance could not mean anything there.
				arms << QStringLiteral( "refused-WW_RENDER_VIEW-walk" );
			} else {
				if ( v == 0 || v > int( ViewUser ) )
					v = int( ViewFront );
				pin.view = ViewState( v );
				pin.haveView = true;
				arms << QStringLiteral( "view" );
			}
		} else {
			pin.view = ViewFront;
			pin.haveView = true;
			arms << QStringLiteral( "view-default-front" );
		}
	}

	pin.arm = arms.isEmpty() ? QStringLiteral( "none" ) : arms.join( QChar( '/' ) );
	return pin;
}

void GLView::wwApplyCameraPinNow()
{
	if ( !wwPin.active )
		return;

	// Whatever asked for a recentre does not get one while a pin is armed.
	doCenter = false;

	if ( wwPin.haveView ) {
		// setOrientation() cannot be used here: it returns early when the
		// requested state is already the current one, which is how the old
		// pin came to work on ViewUser and nowhere else.
		const int i = int( wwPin.view ) - int( ViewTop );
		if ( i >= 0 && i <= 5 )
			Rot = viewRotations[i];
		else if ( wwPin.view == ViewUser )
			Rot = wwBlenderStartupRotation;
		view = wwPin.view;
		// WW_RENDER_PITCH tilts a pinned side view up by that many degrees (the sky shots)
		if ( wwEnvIsSet( "WW_RENDER_PITCH" ) )
			Rot[0] -= wwEnvStr( "WW_RENDER_PITCH" ).toFloat();
		// WW_RENDER_YAW turns it about the vertical by that many degrees (aim a pinned shot at a landmark, e.g. the
		// Boston skyline from the Concord overlook); added to the heading the view itself carries
		if ( wwEnvIsSet( "WW_RENDER_YAW" ) )
			Rot[2] += wwEnvStr( "WW_RENDER_YAW" ).toFloat();
	}

	if ( wwPin.haveCenter )
		Pos = -wwPin.center;

	const double asp = ( aspect > 1.0e-6 ) ? aspect : 1.0;

	if ( wwPin.haveOrtho ) {
		perspectiveMode = false;
		const double halfH = double( wwPin.orthoHalfWidth ) / asp;
		// In an orthographic projection the eye distance changes nothing but the clip planes, so Dist carries
		// it and Zoom carries the scale: glProjection() uses Dist / Zoom as the half-height.
		const double eye = wwPin.haveDist ? double( wwPin.dist ) : ( 4.0 * halfH );
		Dist = float( eye * 0.5 );
		Zoom = ( halfH > 1.0e-9 ) ? ( double( Dist ) / halfH ) : 1.0;
	} else {
		perspectiveMode = true;
		Zoom = 1.0;
		if ( wwPin.haveFov )
			cfg.fov = wwPin.fov;
		if ( wwPin.haveDist )
			Dist = wwPin.dist * 0.5f;	// viewTransform() puts the eye at Dist * 2
	}
}

void GLView::wwApplyCameraPin( const GLView::WwCameraPin & pin )
{
	wwPin = pin;
	if ( !wwPin.active )
		return;
	wwApplyCameraPinNow();
	update();
}

void GLView::wwClearCameraPin()
{
	wwPin = WwCameraPin();
}

double GLView::wwUnitsPerPixel() const
{
	const double vpW = double( std::max( 1, pixelWidth ) );
	const double asp = ( aspect > 1.0e-6 ) ? aspect : 1.0;
	double	halfW;
	if ( isPerspectiveProjection() ) {
		const double eye = double( Dist ) * 2.0;
		halfW = std::tan( ( cfg.fov / Zoom ) / 360.0 * M_PI ) * eye * asp;
	} else {
		halfW = ( double( Dist ) / Zoom ) * asp;
	}
	return ( vpW > 0.0 ) ? ( 2.0 * halfW / vpW ) : 0.0;
}

QString GLView::wwCameraCensus( const char * stage ) const
{
	auto f4 = []( double v ) { return QString::number( v, 'f', 4 ); };
	const bool persp = isPerspectiveProjection();
	const double eye = double( Dist ) * 2.0;
	const double asp = ( aspect > 1.0e-6 ) ? aspect : 1.0;
	const double halfH = persp ? ( std::tan( ( cfg.fov / Zoom ) / 360.0 * M_PI ) * eye )
							   : ( double( Dist ) / Zoom );
	const Vector3 lookAt = -Pos;
	QString s = QString::fromLatin1( stage );
	s += QStringLiteral( " arm=" ) + ( wwPin.active ? wwPin.arm : QStringLiteral( "unpinned" ) );
	s += QStringLiteral( " view=" ) + QString::number( int( view ) );
	s += QStringLiteral( " rot=" ) + f4( Rot[0] ) + QLatin1Char( ',' ) + f4( Rot[1] )
		+ QLatin1Char( ',' ) + f4( Rot[2] );
	s += QStringLiteral( " lookat=" ) + f4( lookAt[0] ) + QLatin1Char( ',' ) + f4( lookAt[1] )
		+ QLatin1Char( ',' ) + f4( lookAt[2] );
	s += QStringLiteral( " eye=" ) + f4( eye );
	s += QStringLiteral( " dist=" ) + f4( double( Dist ) );
	s += QStringLiteral( " zoom=" ) + f4( double( Zoom ) );
	s += QStringLiteral( " persp=" ) + QString::number( persp ? 1 : 0 );
	s += QStringLiteral( " fov=" ) + f4( double( cfg.fov ) );
	s += QStringLiteral( " halfW=" ) + f4( halfH * asp );
	s += QStringLiteral( " halfH=" ) + f4( halfH );
	s += QStringLiteral( " vp=" ) + QString::number( pixelWidth ) + QLatin1Char( 'x' )
		+ QString::number( pixelHeight );
	s += QStringLiteral( " upp=" ) + QString::number( wwUnitsPerPixel(), 'f', 6 );
	return s;
}

void GLView::wwLogCameraCensus( const char * stage ) const
{
	QString path = wwEnvStr( "WW_CAMERA_CENSUS" );
	if ( path.isEmpty() )
		path = QApplication::applicationDirPath() + QStringLiteral( "/ww_camera_pin.log" );
	// One process, one file: the first record of a run truncates it, so a gate
	// reads THIS run's camera and never the last one's.
	static bool	started = false;
	QFile f( path );
	if ( !f.open( started ? ( QIODevice::Append | QIODevice::Text )
						  : ( QIODevice::WriteOnly | QIODevice::Text ) ) )
		return;
	started = true;
	QTextStream ts( &f );
	ts << wwCameraCensus( stage ) << "\n";
}


void GLView::flipOrientation()
{
	ViewState tmp = ViewDefault;

	switch ( view ) {
	case ViewTop:
		tmp = ViewBottom;
		break;
	case ViewBottom:
		tmp = ViewTop;
		break;
	case ViewLeft:
		tmp = ViewRight;
		break;
	case ViewRight:
		tmp = ViewLeft;
		break;
	case ViewFront:
		tmp = ViewBack;
		break;
	case ViewBack:
		tmp = ViewFront;
		break;
	case ViewUser:
	default:
		view = tmp;
		if ( Node * node = scene->getNode( model, scene->currentBlock ); node )
			Pos = node->bounds().center * -2.0f - Pos;
		else
			Pos = scene->bounds().center * -2.0f - Pos;
		Rot[0] = ( Rot[0] < 0.0f ? -180.0f : 180.0f ) - Rot[0];
		Rot[1] *= -1.0f;
		Rot[2] = ( Rot[2] < 0.0f ? 180.0f : -180.0f ) + Rot[2];
		update();
		return;
	}

	setOrientation( tmp, false );
}

void GLView::setOrientation( GLView::ViewState state, bool recenter )
{
	wwCameraLog( "setOrientation", Rot, int( state ) );
	if ( state == view )
		return;

	if ( int i = int( state ) - int( ViewTop ); i >= 0 && i <= 5 ) {
		Rot = viewRotations[i];
		update();
	} else if ( state == ViewUser ) {
		// ViewUser is a real destination now, not just the label for "somebody
		// orbited": it is the startup view. Without this the only way into it
		// was construction, so nothing could ask for it or test it.
		Rot = wwBlenderStartupRotation;
		update();
	}

	view = state;

	// Recenter
	if ( recenter )
		center();
}

GLView::ViewState GLView::axisAlignedViewState() const
{
	Matrix current;
	current.fromEuler( deg2rad( Rot[0] ), deg2rad( Rot[1] ), deg2rad( Rot[2] ) );
	for ( int i = 0; i < 6; i++ ) {
		Matrix candidate;
		candidate.fromEuler( deg2rad( viewRotations[i][0] ), deg2rad( viewRotations[i][1] ),
			deg2rad( viewRotations[i][2] ) );
		float maxDifference = 0.0f;
		for ( int row = 0; row < 3; row++ )
			for ( int column = 0; column < 3; column++ )
				maxDifference = std::max( maxDifference,
					std::fabs( current( row, column ) - candidate( row, column ) ) );
		if ( maxDifference <= 1.0e-4f )
			return ViewState( int( ViewTop ) + i );
	}
	return ViewDefault;
}

void GLView::updateViewpoint()
{
	switch ( view ) {
	case ViewTop:
	case ViewBottom:
	case ViewLeft:
	case ViewRight:
	case ViewFront:
	case ViewBack:
	case ViewUser:
		emit viewpointChanged();
		break;
	default:
		break;
	}
}

void GLView::flush()
{
	wwVkDirectSceneClearCache();
	if ( textures )
		textures->flush();
}

bool GLView::wwCellStreamFrame()
{
	if ( !model || !scene )
		return false;
	const Transform v = viewTransform();
	Vector3 eye = v.rotation.inverted() * Vector3( -v.translation[0], -v.translation[1], -v.translation[2] );
	if ( v.scale != 0.0f )
		eye = eye / v.scale;
	if ( !cellStreamTick( model, scene, eye ) )
		return false;
	update();
	return true;
}

void GLView::wwCellStreamEvict()
{
	// file textures no paint has bound for a while (a cell that left, mostly) are freed every
	// few seconds, in a paint (the context is current). What the last 3 paints bound stays however slow they were:
	// a wall clock alone freed the textures of a paint longer than the keep, which loaded them all again
	// lane STREAMTEX4 (STREAMTEX2's fence): the frees whose fence the GPU passed go now (handles, then names)
	if ( textures )
		textures->wwGraveSweep();
	// MODULES1: the archive pages that reads touched leave the working set every 2 s; the game keeps only the
	// archives' index and reads what it needs (red WW_ARCHIVE_TRIM_RED=1: they stay until Windows trims them)
	{
		static QElapsedTimer trimClock;
		WW_SWITCH_STATIC( bool, trimRed, wwEnvIsSet( "WW_ARCHIVE_TRIM_RED" ) && wwEnv( "WW_ARCHIVE_TRIM_RED" ) != "0" );
		static std::atomic<bool> trimBusy { false };	// on a worker: the walk over the views must not hold a paint
		if ( !trimRed && model && ( !trimClock.isValid() || trimClock.elapsed() >= 2000 ) && !trimBusy.exchange( true ) ) {
			trimClock.start();
			std::thread( [] {
				WwHw::Busy wwBusy( WwHw::BusyTrim );	// lane EMPTY240 R3-1, R5-4: by kind
				FileBuffer::trimMappedViews();
				trimBusy = false;
			} ).detach();
		}
	}
	if ( !textures || !model || !cellStreamOn( model ) )
		return;
	static QElapsedTimer clock;
	static std::uint32_t nextEvict = 0;
	static std::uint32_t paintSec[4] = { 0, 0, 0, 0 };
	static std::uint32_t paints = 0;
	/* MODULES1 R7 item 7: both keeps follow a live set of WW_CELL_STREAM_TEXKEEP / _GEOKEEP (their readers re-read, but
	 * the first value was held here). Red WW_R7LIVE_RED=1 (launch): the first values stay. */
	static const std::uint32_t keepOnce = std::uint32_t( cellStreamTexKeepSec() );
	static const bool keepStuck = qgetenv( "WW_R7LIVE_RED" ).trimmed() == "1";
	const std::uint32_t keep = keepStuck ? keepOnce : std::uint32_t( cellStreamTexKeepSec() );
	if ( !clock.isValid() )
		clock.start();
	const std::uint32_t sec = std::uint32_t( clock.elapsed() / 1000 ) + 1U;
	textures->setUseTick( sec );
	// cached meshes by the same rule (undrawn for the keep and by the last 3 paints), on the
	// cache's paint counter; red WW_STREAM1_RED=geokeep leaves them to the cache's own ~1800 paints
	static GeoKeepClock geoClock;
	static const std::uint32_t geoKeepOnce = std::uint32_t( cellStreamGeoKeepSec() );
	const std::uint32_t geoKeep = keepStuck ? geoKeepOnce : std::uint32_t( cellStreamGeoKeepSec() );
	static std::uint32_t keepSaid = ~0U;
	if ( keepSaid != keep * 1000U + geoKeep ) {
		keepSaid = keep * 1000U + geoKeep;
		fprintf( stderr, "stream keep: an undrawn texture stays %u s, an undrawn mesh %u s%s\n", keep, geoKeep,
			keepStuck ? " (RED WW_R7LIVE_RED: the first values, a live set changes nothing)" : " (WW_CELL_STREAM_TEXKEEP / _GEOKEEP, live)" );
	}
	static const bool geoRed = PassTime::stream1Red( "geokeep" );
	if ( NifSkopeOpenGLContext * cx = scene ? scene->renderer : nullptr; cx && !geoRed ) {
		if ( const std::uint32_t since = geoClock.paint( sec, cx->wwCacheEpoch(), geoKeep ) )
			cellStreamCountGeoEvicted( model, cx->evictUndrawnSince( since ) );
	}
	paintSec[paints++ & 3U] = sec;
	/* lane PERFFIX4: THE POOL (src/gl/texpool.h). Textures stay until the resident bytes pass the preset's budget, then
	 * the least recently bound go first; never what the last 3 paints bound. The 5 s timer below freed everything
	 * unbound for 5 s and read 1456 of them again on a walk (driver pools x1.275). Red WW_STREAM1_RED=texpool: the
	 * timer. WW_CELL_STREAM_TEXKEEP=0 still keeps everything.
	 * lane STREAMTEX3: over the budget, the textures whose cells all left go first, then those no streamed cell named,
	 * and never one a loaded cell names (cellstreamtex.h); red WW_CELL_STREAMTEX_RED=off: by last bind alone */
	static const bool poolRed = PassTime::stream1Red( "texpool" );
	// lane GAPFIX1: a freed file is read ahead again when its cell comes back (stream1 FINAL: it was read on this
	// thread, a hitch). Red WW_STREAM1_RED=texredo
	static const bool redoRed = PassTime::stream1Red( "texredo" );
	// lane STREAMTEX4: a freed texture's handle and names wait for a fence taken after the free; red
	// WW_CELL_STREAMTEX_RED=unfenced (nofence): freed at once, as before
	const bool fenced = !cellStreamTexUnfenced();
	if ( !poolRed ) {
		if ( !keep || paints < 4 || sec < nextEvict )
			return;
		nextEvict = sec + 2U;
		QStringList freedP;	// lane STREAMTEX1: the names go to the stream's census whatever the reds
		cellStreamCountEvicted( model, textures->evictPool( cellStreamTexPoolBytes(), paintSec[paints & 3U], &freedP,
			cellStreamTexTiers( model ), fenced ) );
		for ( const QString & n : freedP ) {
			cellStreamTexFreed( model, n );
			if ( !redoRed )
				CellTexAhead::forget( model, n );
		}
		return;
	}
	if ( !keep || paints < 4 || sec < nextEvict || sec <= keep )
		return;
	nextEvict = sec + 2U;
	const std::uint32_t threePaintsAgo = paintSec[paints & 3U];   // the oldest of the 4 kept, this one included
	const std::uint32_t before = std::min( sec - keep, threePaintsAgo );
	if ( !before )
		return;
	QStringList freed;
	cellStreamCountEvicted( model, textures->evictUnused( before, &freed, fenced ) );
	for ( const QString & n : freed ) {
		cellStreamTexFreed( model, n );
		if ( !redoRed )
			CellTexAhead::forget( model, n );
	}
}

void GLView::wwCellStreamFlush()
{
	makeCurrent();
	flush();
	if ( scene && scene->renderer )
		scene->renderer->flushCache();
	doneCurrent();
}


/*
 *  NifModel
 */

void GLView::setNif( NifModel * nif )
{
	wwVkDirectSceneClearCache();
	if ( model ) {
		// disconnect( model ) may not work with new Qt5 syntax...
		// it says the calls need to remain symmetric to the connect() ones.
		// Otherwise, use QMetaObject::Connection
		disconnect( model );
	}

	model = nif;

	if ( model ) {
		connect( model, &NifModel::dataChanged, this, &GLView::dataChanged );
		connect( model, &NifModel::linksChanged, this, &GLView::modelLinked );
		connect( model, &NifModel::modelReset, this, &GLView::modelChanged );
		connect( model, &NifModel::destroyed, this, &GLView::modelDestroyed );
		Dist = ( model->getBSVersion() < 170 ? 1228.8f : 19.2f );
	}

	doCompile = 2;
}

void GLView::setCurrentIndex( const QModelIndex & index )
{
	if ( !( model && index.model() == model ) )
		return;

	scene->currentBlock = model->getBlockIndex( index );
	scene->currentIndex = index.sibling( index.row(), 0 );

	if ( soloMode )
		updateSoloNode();

	update();
}

void GLView::updateSoloNode()
{
	int solo = -1;

	if ( soloMode && model && scene->currentBlock.isValid() ) {
		// walk up to the nearest NiAVObject so properties/shaders resolve to their owner
		int b = model->getBlockNumber( QModelIndex( scene->currentBlock ) );
		while ( b >= 0 && !model->blockInherits( model->getBlockIndex( b ), "NiAVObject" ) )
			b = model->getParent( b );
		solo = b;
	}

	if ( scene->soloNode != solo ) {
		scene->soloNode = solo;
		scene->invalidateBounds();
		update();
	}
}

void GLView::setSoloMode( bool enable )
{
	soloMode = enable;
	updateSoloNode();

	if ( !enable && scene->soloNode >= 0 ) {
		scene->soloNode = -1;
		scene->invalidateBounds();
		update();
	}
}

void GLView::setSoloBlock( int blockNumber )
{
	scene->soloNode = blockNumber;
	scene->invalidateBounds();
	update();
}

/*
 *  Modal transform gizmo (Blender style: G/R/S, X/Y/Z, LMB commit, Esc cancel)
 */

float GLView::gizmoSnapStep = 1.0f;
float GLView::gizmoRotSnapDeg = 5.0f;
float GLView::gizmoSizeMul = 1.75f;
float GLView::wireWidthMul = 1.0f;
float GLView::vertexPointSize = 5.0f;
float GLView::selLineWidth = 2.0f;

bool GLView::escapeHasUse() const
{
	return cellEditActive() || freeCamera || gizmoMode != 0 || elemTransform || boxSelecting || circleSelecting || knifeActive
		|| loopCutActive || riggingWeightPaintMode || vertexPaintMode || segmentPaintMode || physicsPreview.active()
		|| ( editMode && !pickedElems.isEmpty() );
}

void GLView::updateFlyClipCursor( bool on )
{
#ifdef Q_OS_WIN
	if ( on && freeCamera && flyGrab ) {
		HWND hwnd = reinterpret_cast<HWND>( winId() );
		if ( hwnd && IsWindow( hwnd ) ) {
			RECT rc {};
			if ( GetClientRect( hwnd, &rc ) && rc.right > rc.left && rc.bottom > rc.top ) {
				MapWindowPoints( hwnd, nullptr, reinterpret_cast<POINT *>( &rc ), 2 );
				if ( ClipCursor( &rc ) )
					flyClipped = true;
				return;
			}
		}
	}
	if ( flyClipped ) {
		ClipCursor( nullptr );
		flyClipped = false;
	}
#else
	( void ) on;
#endif
}

void GLView::updateFlyRawInput( bool on )
{
#ifdef Q_OS_WIN
	if ( on && flyGrab ) {
		HWND hwnd = reinterpret_cast<HWND>( winId() );
		if ( hwnd && IsWindow( hwnd ) ) {
			RAWINPUTDEVICE rid {};
			rid.usUsagePage = 0x01;	// HID_USAGE_PAGE_GENERIC
			rid.usUsage = 0x02;		// HID_USAGE_GENERIC_MOUSE
			rid.dwFlags = 0;
			rid.hwndTarget = hwnd;
			if ( RegisterRawInputDevices( &rid, 1, sizeof( rid ) ) )
				flyRawInput = true;
		}
		updateFlyClipCursor( true );
		return;
	}
	updateFlyClipCursor( false );
	if ( flyRawInput ) {
		RAWINPUTDEVICE rid {};
		rid.usUsagePage = 0x01;
		rid.usUsage = 0x02;
		rid.dwFlags = RIDEV_REMOVE;
		rid.hwndTarget = nullptr;
		RegisterRawInputDevices( &rid, 1, sizeof( rid ) );
		flyRawInput = false;
	}
#else
	( void ) on;
#endif
}

bool GLView::nativeEvent( const QByteArray & eventType, void * message, qintptr * result )
{
#ifdef Q_OS_WIN
	if ( freeCamera && flyGrab && flyRawInput && message && eventType == "windows_generic_MSG" ) {
		const MSG * msg = static_cast<const MSG *>( message );
		if ( msg->message == WM_INPUT ) {
			UINT sz = 0;
			if ( GetRawInputData( reinterpret_cast<HRAWINPUT>( msg->lParam ), RID_INPUT, nullptr, &sz, sizeof( RAWINPUTHEADER ) ) == 0 && sz > 0 ) {
				std::uint8_t stackBuf[128];
				std::vector<std::uint8_t> heapBuf;
				std::uint8_t * ptr = stackBuf;
				if ( sz > sizeof( stackBuf ) ) {
					heapBuf.resize( sz );
					ptr = heapBuf.data();
				}
				if ( GetRawInputData( reinterpret_cast<HRAWINPUT>( msg->lParam ), RID_INPUT, ptr, &sz, sizeof( RAWINPUTHEADER ) ) == sz ) {
					const RAWINPUT * raw = reinterpret_cast<const RAWINPUT *>( ptr );
					if ( raw->header.dwType == RIM_TYPEMOUSE ) {
						if ( ( raw->data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE ) != 0 ) {
							// RDP / VM / absolute pointing device: release raw mouse hook so mouseMoveEvent takes over
							updateFlyRawInput( false );
							QCursor::setPos( mapToGlobal( QPoint( width() / 2, height() / 2 ) ) );
						} else {
							const LONG dx = raw->data.mouse.lLastX;
							const LONG dy = raw->data.mouse.lLastY;
							if ( dx != 0 || dy != 0 ) {
								if ( !wwFlyResyncOnly( flyResync ) )
									freeCameraLook( float( dy ) * 0.2f, float( dx ) * 0.2f );
							}
						}
					}
				}
			}
			// Always let DefWindowProc run on WM_INPUT per Win32 spec to release the input handle
			return false;
		}
	}
#endif
	return QWindow::nativeEvent( eventType, message, result );
}

void GLView::setFreeCamera( bool on )
{
	if ( freeCamera == on )
		return;
	if ( on && riggingWeightPaintStroke ) {
		emit riggingWeightStrokeEnded( false );
		riggingWeightPaintStroke = false;
		mouseButtonState &= ~std::uint32_t( Qt::LeftButton );
	}
	if ( on && segmentPaintStroke ) {
		emit segmentPaintStrokeEnded( false );
		segmentPaintStroke = false;
		mouseButtonState &= ~std::uint32_t( Qt::LeftButton );
	}
	freeCamera = on;
	kbdState = 0;
	if ( on ) {
		requestActivate();
		// grab the keyboard for the whole flight: transient focus steals
		// (tooltips, dock updates) must not stop WASD delivery
		setKeyboardGrabEnabled( true );
		setCursor( Qt::BlankCursor );	// FPS-style: hide cursor, show a crosshair
		const QPoint center( width() / 2, height() / 2 );
		if ( flyGrab ) {
			QCursor::setPos( mapToGlobal( center ) );
			updateFlyRawInput( true );
		}
		flyResync = false;
		lastPos = QPointF( center );
		emit gizmoStatus( tr( "Free camera: move the mouse to look, WASD to fly, Q/E down/up, hold Shift to speed up (Shift+F or Esc to exit)" ) );
	} else {
		updateFlyRawInput( false );
		setKeyboardGrabEnabled( false );
		if ( flyGrab )
			QCursor::setPos( mapToGlobal( QPoint( width() / 2, height() / 2 ) ) );
		if ( riggingWeightPaintBrushActive() ) {
			riggingWeightPaintPos = QPointF( mapFromGlobal( QCursor::pos() ) );
			setCursor( Qt::BlankCursor );
			emit gizmoStatus( tr( "Weight Paint - Brush: LMB paints, wheel = zoom, Tab = Object Mode, RMB/Esc = done" ) );
		} else if ( vertexPaintBrushActive() ) {
			vertexPaintPos = QPointF( mapFromGlobal( QCursor::pos() ) );
			setCursor( Qt::BlankCursor );
			emit gizmoStatus( tr( "Vertex Paint - Brush: LMB paints, wheel = zoom, Tab = Object Mode, RMB/Esc = done" ) );
		} else if ( segmentPaintBrushActive() ) {
			segmentPaintPos = QPointF( mapFromGlobal( QCursor::pos() ) );
			setCursor( Qt::BlankCursor );
			emit gizmoStatus( tr( "Segment Paint - Brush: LMB assigns/removes faces, wheel = zoom, Tab = Object Mode" ) );
		} else {
			unsetCursor();
			emit gizmoStatus( riggingWeightPaintMode
				? tr( "Weight Paint - Select: 1/2/3 vertex/edge/face, Ctrl+X fills, Tab = brush" )
				: vertexPaintMode ? tr( "Vertex Paint - Select: 1/2/3 vertex/edge/face, Tab = brush" )
				: segmentPaintMode ? tr( "Segment Paint - Face Select: selection masks painting, Tab = brush" )
				: QString() );
		}
	}
	update();
}

void GLView::freeCameraLook( float dPitch, float dYaw )
{
	// eye_world = -Pos + R^-1 * (0,0,2*Dist); keep it fixed while rotating so
	// the camera looks around its own position instead of orbiting the scene
	Matrix R;
	R.fromEuler( deg2rad( Rot[0] ), deg2rad( Rot[1] ), deg2rad( Rot[2] ) );
	Rot[0] += dPitch;
	Rot[2] += dYaw;
	Rot[0] = std::min( std::max( Rot[0], -179.9f ), 179.9f );
	Matrix R2;
	R2.fromEuler( deg2rad( Rot[0] ), deg2rad( Rot[1] ), deg2rad( Rot[2] ) );
	Vector3 d( 0.0f, 0.0f, 2.0f * float( Dist ) );
	Pos += R2.inverted() * d - R.inverted() * d;
	update();
}

/*
 *  Blender-style navigation gizmo (top-right axis-ball widget)
 */

void GLView::navGizmoLayout( QPointF & center, float & radius, float & ballRadius ) const
{
	radius = 38.0f;
	ballRadius = 10.0f;
	center = QPointF( width() - radius - 18.0f, radius + 18.0f );
}

void GLView::navGizmoBalls( QPointF pos[6], float depth[6] ) const
{
	QPointF center;
	float R, ballR;
	navGizmoLayout( center, R, ballR );

	Matrix vtr;
	vtr.fromEuler( deg2rad( Rot[0] ), deg2rad( Rot[1] ), deg2rad( Rot[2] ) );
	float d = R - ballR;
	// world axis k appears in view space at column k of the rotation matrix;
	// screen y is flipped, view-space z is depth (positive = toward the camera)
	for ( int k = 0; k < 3; k++ ) {
		float sx = vtr( 0, k ), sy = vtr( 1, k ), dz = vtr( 2, k );
		pos[k * 2]     = center + QPointF(  sx * d, -sy * d );  depth[k * 2]     =  dz;  // +axis
		pos[k * 2 + 1] = center + QPointF( -sx * d,  sy * d );  depth[k * 2 + 1] = -dz;  // -axis
	}
}

void GLView::wwSetNavGizmoOff( bool off )
{
	// AIRPERF1 round 3: full screen on = no gizmo. The draw and the hit test both read navGizmoOff.
	navGizmoOff = off;
	if ( off ) {
		navGizmoHover = -1;
		navGizmoDrag = false;
	}
	update();
}

int GLView::navGizmoHitTest( const QPointF & p ) const
{
	if ( navGizmoOff )
		return -1;	// AIRPERF1 round 3: no hover, no axis snap, no ring drag while it is not drawn
	QPointF center;
	float R, ballR;
	navGizmoLayout( center, R, ballR );

	QPointF pos[6];
	float depth[6];
	navGizmoBalls( pos, depth );

	int best = -1;
	float bestDepth = -1.0e9f;
	float hitR = ballR + 3.0f;
	for ( int i = 0; i < 6; i++ ) {
		QPointF d = p - pos[i];
		if ( ( d.x() * d.x() + d.y() * d.y() ) <= hitR * hitR && depth[i] > bestDepth ) {
			best = i;
			bestDepth = depth[i];
		}
	}
	if ( best >= 0 )
		return best;

	// inside the surrounding circle -> orbit ring
	QPointF dc = p - center;
	if ( ( dc.x() * dc.x() + dc.y() * dc.y() ) <= R * R )
		return 6;
	return -1;
}

void GLView::snapToAxis( int axis )
{
	int k = axis / 2;              // 0 = X, 1 = Y, 2 = Z
	bool neg = ( axis & 1 );

	Vector3 back( 0.0f, 0.0f, 0.0f );
	back[k] = neg ? -1.0f : 1.0f;  // view "back" axis = the clicked world axis
	// choose an up vector that is not parallel to the view direction (Z-up world)
	Vector3 up = ( k == 2 ) ? Vector3( 0.0f, 1.0f, 0.0f ) : Vector3( 0.0f, 0.0f, 1.0f );
	Vector3 right = Vector3::crossproduct( up, back ); right.normalize();
	up = Vector3::crossproduct( back, right ); up.normalize();

	Matrix R;
	R( 0, 0 ) = right[0]; R( 0, 1 ) = right[1]; R( 0, 2 ) = right[2];
	R( 1, 0 ) = up[0];    R( 1, 1 ) = up[1];    R( 1, 2 ) = up[2];
	R( 2, 0 ) = back[0];  R( 2, 1 ) = back[1];  R( 2, 2 ) = back[2];

	float x, y, z;
	R.toEuler( x, y, z );
	view = ViewUser;
	setRotation( rad2deg( x ), rad2deg( y ), rad2deg( z ) );
	updateViewpoint();
}

void GLView::drawNavGizmo( QPainter & painter )
{
	QPointF center;
	float R, ballR;
	navGizmoLayout( center, R, ballR );

	QPointF pos[6];
	float depth[6];
	navGizmoBalls( pos, depth );

	painter.setRenderHint( QPainter::Antialiasing, true );
	painter.setRenderHint( QPainter::TextAntialiasing, true );

	// subtle round background when hovered or dragging
	if ( navGizmoHover >= 0 || navGizmoDrag ) {
		painter.setPen( Qt::NoPen );
		painter.setBrush( QColor( 255, 255, 255, 26 ) );
		painter.drawEllipse( center, R + 3.0f, R + 3.0f );
	}

	const QColor axisCol[3] = {
		QColor( 226,  87,  87 ),   // X red
		QColor( 140, 200,  75 ),   // Y green
		QColor(  70, 138, 235 )    // Z blue
	};
	const char * axisLabel[3] = { "X", "Y", "Z" };

	// draw far balls first so nearer ones overlap them
	int order[6] = { 0, 1, 2, 3, 4, 5 };
	std::sort( order, order + 6, [&]( int a, int b ) { return depth[a] < depth[b]; } );

	QFont font = painter.font();
	font.setPixelSize( int( ballR * 1.35f ) );
	font.setBold( true );
	painter.setFont( font );

	for ( int idx = 0; idx < 6; idx++ ) {
		int i = order[idx];
		int k = i / 2;
		bool positive = !( i & 1 );
		bool hover = ( i == navGizmoHover );
		// dim balls that point away from the camera
		float t = ( depth[i] + 1.0f ) * 0.5f;         // 0 (far) .. 1 (near)
		float alpha = 0.35f + 0.65f * t;
		QColor col = axisCol[k];

		// line from centre to the positive axis ball edge (clipped at ballR with FlatCap like PBRM Editor)
		if ( positive ) {
			const QPointF delta = pos[i] - center;
			const qreal len = std::hypot( delta.x(), delta.y() );
			if ( len > ballR ) {
				const QPointF stemEnd = pos[i] - delta * ( ballR / len );
				QColor lc = col; lc.setAlphaF( alpha );
				QPen pen( lc, 2.2f );
				pen.setCapStyle( Qt::FlatCap );
				painter.setPen( pen );
				painter.drawLine( center, stemEnd );
			}
		}

		if ( positive || hover ) {
			QColor fill = col; fill.setAlphaF( positive ? alpha : ( 0.25f + 0.5f * t ) );
			painter.setBrush( fill );
			painter.setPen( hover ? QPen( QColor( 255, 255, 255, 230 ), 1.6f ) : Qt::NoPen );
			painter.drawEllipse( pos[i], ballR, ballR );
			// axis letter on positive balls
			if ( positive ) {
				painter.setPen( QColor( 20, 20, 20, int( 255 * alpha ) ) );
				painter.drawText( QRectF( pos[i].x() - ballR, pos[i].y() - ballR, ballR * 2, ballR * 2 ),
				                  Qt::AlignCenter, axisLabel[k] );
			}
		} else {
			// negative axis: hollow ring
			QColor ring = col; ring.setAlphaF( alpha );
			painter.setBrush( QColor( 0, 0, 0, int( 90 * alpha ) ) );
			painter.setPen( QPen( ring, 1.8f ) );
			painter.drawEllipse( pos[i], ballR, ballR );
		}
	}
}

void GLView::drawCursorOverlay( QPainter & painter )
{
	// Blender-style 3D cursor: red/white dashed circle with four crosshair
	// ticks, drawn at constant screen size at the projected cursor position
	QPointF sp;
	if ( !worldToScreen( cursorPos, sp ) )
		return;

	painter.setRenderHint( QPainter::Antialiasing, true );
	const qreal r = 6.5;

	// red base circle, then white dashes over it -> alternating red/white
	painter.setBrush( Qt::NoBrush );
	painter.setPen( QPen( QColor( 214, 56, 56 ), 1.6 ) );
	painter.drawEllipse( sp, r, r );
	QPen dashPen( QColor( 255, 255, 255 ), 1.6 );
	dashPen.setDashPattern( { 2.2, 2.2 } );
	painter.setPen( dashPen );
	painter.drawEllipse( sp, r, r );

	// dark crosshair ticks just outside the circle
	painter.setPen( QPen( QColor( 10, 10, 10, 235 ), 1.4 ) );
	const qreal t0 = r + 1.5, t1 = r + 6.0;
	painter.drawLine( sp + QPointF( t0, 0 ), sp + QPointF( t1, 0 ) );
	painter.drawLine( sp - QPointF( t0, 0 ), sp - QPointF( t1, 0 ) );
	painter.drawLine( sp + QPointF( 0, t0 ), sp + QPointF( 0, t1 ) );
	painter.drawLine( sp - QPointF( 0, t0 ), sp - QPointF( 0, t1 ) );
}

void GLView::wwSetPathCamera( bool on, const Vector3 & eye, const Vector3 & at, float fov )
{
	wwPathActive = on;
	wwPathEye = eye;
	wwPathAt = at;
	wwPathFov = fov;
}

// every reader of the view (paintGL, the shots, the path frames, the picks, the favorites) takes it through
// the bounds gate.
Transform GLView::viewTransform() const
{
	return wwCameraBoundsGate( wwViewTransformRaw() );
}

// a level look along yawDeg (0 north = +y, 90 east = +x) from eye; rows = right, up, back (as the path's)
static Transform wwCamLookYaw( const float eye[3], float yawDeg )
{
	const double a = double( yawDeg ) * M_PI / 180.0;
	const double f[3] = { std::sin( a ), std::cos( a ), 0.0 };
	const double r[3] = { f[1], -f[0], 0.0 };	// f x up(0,0,1)
	const double u[3] = { 0.0, 0.0, 1.0 };
	const double b[3] = { -f[0], -f[1], -f[2] };
	const double * rows[3] = { r, u, b };
	Transform vt;
	for ( int i = 0; i < 3; i++ ) {
		for ( int j = 0; j < 3; j++ )
			vt.rotation( i, j ) = float( rows[i][j] );
		vt.translation[i] = float( -( rows[i][0] * eye[0] + rows[i][1] * eye[1] + rows[i][2] * eye[2] ) );
	}
	return vt;
}

Transform GLView::wwCameraBoundsGate( const Transform & raw ) const
{
	const NifModel * nif = scene ? scene->nifModel : nullptr;
	if ( !cellCamBoundsActive( nif ) ) {	// not a judged cell document, or the red (WW_CAMERA_BOUNDS_RED=allow)
		wwCamKeep.why.clear();
		wwCamKeep.askedValid = false;
		return raw;
	}
	const quint64 gen = cellCamBoundsGen( nif );
	if ( wwCamDoc != nif || wwCamDocGen != gen ) {	// a new open: the old document's last view is not this one's
		wwCamDoc = nif;
		wwCamDocGen = gen;
		wwCamKeep.reset();
	}
	/* the memo, the kept view and the write-back are WwCamBounds::Keeper (src/cellcambounds.h). The
	 * free camera's state is Pos / Rot / Dist (the fly keys, the readouts and the favorites read them); a refusal of a
	 * view made from it puts the kept pose back there. A path camera or a pinned harness camera is never written. */
	struct Ops
	{
		GLView * v;
		const NifModel * nif;
		bool same( const Transform & p, const Transform & q ) const
		{
			for ( int i = 0; i < 3; i++ ) {
				if ( p.translation[i] != q.translation[i] )
					return false;
				for ( int j = 0; j < 3; j++ )
					if ( p.rotation( i, j ) != q.rotation( i, j ) )
						return false;
			}
			return p.scale == q.scale;
		}
		WwCamBounds::Verdict judge( const Transform & t, QString * why, QString * key ) const
		{
			const Vector3 e = t.rotation.inverted() * ( Vector3() - t.translation );
			return cellCamBoundsJudge( nif, e[0], e[1], e[2], why, key );
		}
		GLView::CameraKeep state() const { return v->keepCamera(); }
		void put( const GLView::CameraKeep & k ) const	// plain member writes: no signal, no repaint call, no recursion
		{
			v->Pos = k.pos;
			v->Rot = k.rot;
			v->Dist = k.dist;
		}
		Transform rawNow() const { return v->wwViewTransformRaw(); }
		bool home( Transform & view, GLView::CameraKeep & st, QString & words ) const
		{
			float h[3];
			float yaw = 0.0f;
			if ( !cellCamBoundsHomeOf( nif, h, yaw ) )
				return false;
			view = wwCamLookYaw( h, yaw );
			// the state that gives that view: wwSpawnAt's level look (Rot x -90), the orbit pivot 2 x Dist ahead
			st = v->keepCamera();
			st.rot = Vector3( -90.0f, 0.0f, yaw );
			Matrix m;
			m.fromEuler( deg2rad( st.rot[0] ), deg2rad( st.rot[1] ), deg2rad( st.rot[2] ) );
			st.pos = Vector3() - Vector3( h[0], h[1], h[2] )
				+ ( v->view != GLView::ViewWalk ? m.inverted() * Vector3( 0.0f, 0.0f, 2.0f * st.dist ) : Vector3() );
			words = QStringLiteral( "the cell's home: eye %1,%2,%3 yaw %4" ).arg( double( h[0] ), 0, 'f', 0 )
				.arg( double( h[1] ), 0, 'f', 0 ).arg( double( h[2] ), 0, 'f', 0 ).arg( double( yaw ), 0, 'f', 1 );
			return true;
		}
		void say( const QString & why, WwCamBounds::Kept k, const QString & homeWords ) const
		{
			QString kept;
			switch ( k ) {
			case WwCamBounds::Kept::Last: kept = QStringLiteral( "kept the last in-bounds view" ); break;
			case WwCamBounds::Kept::LastPut:
				kept = QStringLiteral( "kept the last in-bounds view; the camera put back there" );
				break;
			case WwCamBounds::Kept::Home: kept = homeWords; break;
			case WwCamBounds::Kept::HomePut: kept = homeWords + QStringLiteral( "; the camera put there" ); break;
			case WwCamBounds::Kept::None: kept = QStringLiteral( "no home pose: drawn as asked" ); break;
			}
			qInfo().noquote() << QStringLiteral( "camera refused: %1 (%2)" ).arg( why, kept );
		}
	};
	Ops ops{ const_cast<GLView *>( this ), nif };
	const bool stateDriven = !wwPathActive && !wwPin.active && cfg.upAxis == ZAxis;
	return wwCamKeep.pass( raw, stateDriven, !cellCamBoundsRedHas( "freeze" ), ops );
}

QString GLView::wwCameraBoundsEcho() const
{
	const NifModel * nif = scene ? scene->nifModel : nullptr;
	if ( !cellCamBoundsActive( nif ) )
		return cellCamBoundsRed() && nif ? QStringLiteral( "bounds off (red WW_CAMERA_BOUNDS_RED=allow)" ) : QString();
	( void ) viewTransform();	// the verdict of the view as it stands now
	return wwCamKeep.why.isEmpty() ? QStringLiteral( "bounds ok" )
		: QStringLiteral( "bounds refused (%1)" ).arg( wwCamKeep.why );
}

Transform GLView::wwViewTransformRaw() const
{
	Transform vt;
	if ( wwPathActive ) {
		// look-at from the path's eye to its target, world +Z up, no roll; rows = right, up, back
		const double e[3] = { wwPathEye[0], wwPathEye[1], wwPathEye[2] };
		double f[3] = { wwPathAt[0] - e[0], wwPathAt[1] - e[1], wwPathAt[2] - e[2] };
		auto norm = []( double * v ) {
			const double l = std::sqrt( v[0] * v[0] + v[1] * v[1] + v[2] * v[2] );
			if ( l > 0.0 ) { v[0] /= l; v[1] /= l; v[2] /= l; }
			return l;
		};
		if ( norm( f ) <= 0.0 ) { f[0] = 0.0; f[1] = 1.0; f[2] = 0.0; }
		double up[3] = { 0.0, 0.0, 1.0 };
		if ( std::fabs( f[2] ) > 0.9999 ) { up[0] = 0.0; up[1] = 1.0; up[2] = 0.0; }	// straight up or down
		double r[3] = { f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0] };
		norm( r );
		const double u[3] = { r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0] };
		const double b[3] = { -f[0], -f[1], -f[2] };
		const double * rows[3] = { r, u, b };
		for ( int i = 0; i < 3; i++ ) {
			for ( int j = 0; j < 3; j++ )
				vt.rotation( i, j ) = float( rows[i][j] );
			vt.translation[i] = float( -( rows[i][0] * e[0] + rows[i][1] * e[1] + rows[i][2] * e[2] ) );
		}
		return vt;
	}
	vt.rotation.fromEuler( deg2rad( Rot[0] ), deg2rad( Rot[1] ), deg2rad( Rot[2] ) );
	vt.translation = vt.rotation * Pos;
	if ( cfg.upAxis != ZAxis ) {
		float * r = &( vt.rotation( 0, 0 ) );
		if ( cfg.upAxis == XAxis ) {			// YZX -> XYZ
			FloatVector4::convertVector3( r ).shuffleValues( 0xD2 ).convertToVector3( r );
			FloatVector4::convertVector3( r + 3 ).shuffleValues( 0xD2 ).convertToVector3( r + 3 );
			FloatVector4::convertVector3( r + 6 ).shuffleValues( 0xD2 ).convertToVector3( r + 6 );
		} else if ( cfg.upAxis == YAxis ) {		// ZXY -> XYZ
			FloatVector4::convertVector3( r ).shuffleValues( 0xC9 ).convertToVector3( r );
			FloatVector4::convertVector3( r + 3 ).shuffleValues( 0xC9 ).convertToVector3( r + 3 );
			FloatVector4::convertVector3( r + 6 ).shuffleValues( 0xC9 ).convertToVector3( r + 6 );
		}
	}
	if ( view != ViewWalk )
		vt.translation[2] -= Dist * 2;
	return vt;
}

bool GLView::worldToScreen( const Vector3 & w, QPointF & out ) const
{
	float ww = (float)width(), hh = (float)height();
	if ( ww < 1.0f || hh < 1.0f )
		return false;

	Vector3 c = viewTransform() * w;

	if ( perspectiveMode || view == ViewWalk ) {
		if ( c[2] >= -1.0e-4f )
			return false;	// behind the camera
		float tanF = float( std::tan( ( cfg.fov / Zoom ) / 360.0 * M_PI ) );
		out = QPointF( ww * 0.5 * ( 1.0 + c[0] / ( -c[2] * tanF * aspect ) ),
		               hh * 0.5 * ( 1.0 - c[1] / ( -c[2] * tanF ) ) );
	} else {
		float h2 = float( Dist / Zoom );
		float w2 = h2 * float( aspect );
		out = QPointF( ww * 0.5 * ( 1.0 + c[0] / w2 ), hh * 0.5 * ( 1.0 - c[1] / h2 ) );
	}
	return true;
}

//! Distance from a point to a screen-space segment
static float tlPtSegDist( const QPointF & p, const QPointF & a, const QPointF & b )
{
	QPointF d = b - a;
	float len2 = float( d.x() * d.x() + d.y() * d.y() );
	float t = 0.0f;
	if ( len2 > 1.0e-6f ) {
		t = float( ( ( p.x() - a.x() ) * d.x() + ( p.y() - a.y() ) * d.y() ) / len2 );
		t = std::min( std::max( t, 0.0f ), 1.0f );
	}
	QPointF q = a + d * t;
	return float( std::hypot( p.x() - q.x(), p.y() - q.y() ) );
}

int GLView::gizmoHandleHitTest( const QPointF & pos ) const
{
	if ( !model || !scene || view == ViewWalk )
		return 0;

	int gb;
	if ( editMode && editShapeBlock >= 0 && !pickedElems.isEmpty() ) {
		gb = editShapeBlock;
	} else {
		if ( !scene->currentBlock.isValid() )
			return 0;
		gb = model->getBlockNumber( QModelIndex( scene->currentBlock ) );
		while ( gb >= 0 && !model->blockInherits( model->getBlockIndex( gb ), "NiAVObject" ) )
			gb = model->getParent( gb );
		if ( gb < 0 )
			return 0;
		if ( !model->getIndex( model->getBlockIndex( gb ), "Translation" ).isValid() )
			return 0;
	}
	QModelIndex iGb = model->getBlockIndex( gb );

	Matrix basis = gizmoBasis( iGb );
	Vector3 P = gizmoPivotPoint( iGb );
	float gs = gizmoScale( P );

	QPointF sp;
	if ( !worldToScreen( P, sp ) )
		return 0;

	// center: view-plane move
	if ( std::hypot( pos.x() - sp.x(), pos.y() - sp.y() ) < 10.0 )
		return 4;

	Vector3 ax[3];
	for ( int i = 0; i < 3; i++ ) {
		Vector3 u;
		u[i] = 1.0f;
		ax[i] = basis * u;
	}

	// scale boxes first: they sit on the arrow shafts
	for ( int i = 0; i < 3; i++ ) {
		QPointF bp;
		if ( worldToScreen( P + ax[i] * ( gs * 0.62f ), bp )
			&& std::hypot( pos.x() - bp.x(), pos.y() - bp.y() ) < 8.0 )
			return 8 + i;
	}

	// plane-move handles: quads between axis pairs (normal = axis i)
	for ( int i = 0; i < 3; i++ ) {
		int j = ( i + 1 ) % 3, k = ( i + 2 ) % 3;
		QPointF pp;
		if ( worldToScreen( P + ( ax[j] + ax[k] ) * ( gs * 0.4f ), pp )
			&& std::hypot( pos.x() - pp.x(), pos.y() - pp.y() ) < 8.0 )
			return 12 + i;
	}

	// move arrows
	for ( int i = 0; i < 3; i++ ) {
		QPointF a, b;
		if ( worldToScreen( P + ax[i] * ( gs * 0.2f ), a )
			&& worldToScreen( P + ax[i] * ( gs * 1.12f ), b )
			&& tlPtSegDist( pos, a, b ) < 7.0f )
			return 1 + i;
	}

	// rotation rings
	for ( int i = 0; i < 3; i++ ) {
		Vector3 u = Vector3::crossproduct( ax[i], ax[( i + 1 ) % 3] );
		u.normalize();
		Vector3 v = Vector3::crossproduct( ax[i], u );
		float r = gs * 0.85f;
		QPointF prev;
		bool prevOk = false;
		float best = 1.0e9f;
		for ( int s = 0; s <= 48; s++ ) {
			float ang = float( s ) * float( M_PI * 2.0 / 48.0 );
			QPointF q;
			if ( !worldToScreen( P + ( u * std::cos( ang ) + v * std::sin( ang ) ) * r, q ) ) {
				prevOk = false;
				continue;
			}
			if ( prevOk )
				best = std::min( best, tlPtSegDist( pos, prev, q ) );
			prev = q;
			prevOk = true;
		}
		if ( best < 6.0f )
			return 5 + i;
	}

	// white view-rotate ring: billboarded circle around the pivot
	{
		Matrix vm;
		vm.fromEuler( deg2rad( Rot[0] ), deg2rad( Rot[1] ), deg2rad( Rot[2] ) );
		Vector3 camRightW( vm( 0, 0 ), vm( 0, 1 ), vm( 0, 2 ) );
		QPointF rp;
		if ( worldToScreen( P + camRightW * ( gs * 1.02f ), rp ) ) {
			float rr = float( std::hypot( rp.x() - sp.x(), rp.y() - sp.y() ) );
			float dd = float( std::hypot( pos.x() - sp.x(), pos.y() - sp.y() ) );
			if ( std::fabs( dd - rr ) < 6.0f )
				return 11;
		}
	}

	return 0;
}

Matrix GLView::gizmoBasis( const QModelIndex & iBlock ) const
{
	return gizmoBasisFor( iBlock, gizmoOrient );
}

Matrix GLView::gizmoBasisFor( const QModelIndex & iBlock, int orient ) const
{
	if ( orient == 1 || orient == 2 ) {
		int b = model->getBlockNumber( iBlock );
		if ( orient == 2 )
			b = model->getParent( b );
		Node * n = ( b >= 0 ) ? scene->getNode( model, model->getBlockIndex( b ) ) : nullptr;
		if ( n )
			return n->worldTrans().rotation;
	} else if ( orient == 3 ) {
		Matrix vm;
		vm.fromEuler( deg2rad( Rot[0] ), deg2rad( Rot[1] ), deg2rad( Rot[2] ) );
		// camera rows become world basis columns (transpose)
		Matrix b;
		for ( int r = 0; r < 3; r++ ) {
			for ( int c = 0; c < 3; c++ )
				b( r, c ) = vm( c, r );
		}
		return b;
	}
	return Matrix();
}

float GLView::gizmoScale( const Vector3 & pivot ) const
{
	// world size for ~90 logical pixels on screen, regardless of camera distance, zoom or projection - the
	// same behaviour as the 2D cursor.
	float hh = std::max( height(), 1 );
	float wpp;
	if ( perspectiveMode || view == ViewWalk ) {
		float depth = -( viewTransform() * pivot )[2];
		float tanF = float( std::tan( ( cfg.fov / Zoom ) / 360.0 * M_PI ) );
		wpp = 2.0f * std::max( depth, 0.01f ) * tanF / hh;
	} else {
		wpp = 2.0f * float( Dist / Zoom ) / hh;
	}
	return std::max( wpp, 1.0e-6f ) * 90.0f * ( gizmoSizeMul / 1.75f );
}

Vector3 GLView::gizmoPivotPoint( const QModelIndex & iBlock ) const
{
	// in edit mode the gizmo sits on the picked elements
	if ( editMode && !pickedElems.isEmpty() && gizmoPivot != 3 )
		return pickedMedian();
	if ( gizmoPivot == 2 && !pickedElems.isEmpty() )
		return pickedMedian();
	if ( gizmoPivot == 3 )
		return cursorPos;
	if ( gizmoPivot == 4 && objActive >= 0 ) {
		// active (last selected) object's origin: multi-selections orbit it
		Node * an = scene->getNode( model, model->getBlockIndex( objActive ) );
		if ( an )
			return an->worldTrans().translation;
	}

	Node * n = scene->getNode( model, iBlock );
	if ( !n )
		return Vector3();
	if ( gizmoPivot == 1 ) {
		BoundSphere bs = n->bounds();
		return bs.center;
	}
	return n->worldTrans().translation;
}

bool GLView::startModalTransform( int mode )
{
	if ( gizmoMode )
		return false;	// a gesture is running; keyPressEvent handles mode switch
	if ( loopCutActive || knifeActive )
		return false;	// a modal tool owns the mouse
	if ( editMode && !pickedElems.isEmpty() && gizmoBeginElement( mode ) )
		return true;
	return gizmoBegin( mode );
}

bool GLView::gizmoBegin( int mode )
{
	if ( !model )
		return false;

	// in object mode transform the ACTIVE selection (which a block-list pick
	// updates via objActive); scene->currentBlock is not always kept in sync
	// with a block-list selection, so relying on it dropped non-shape nodes
	QModelIndex iBlock;
	if ( !editMode && objActive >= 0 )
		iBlock = model->getBlockIndex( objActive );
	if ( !iBlock.isValid() ) {
		if ( !scene->currentBlock.isValid() )
			return false;
		iBlock = model->getBlockIndex( QModelIndex( scene->currentBlock ) );
	}
	// walk up to the nearest transformable object
	int b = model->getBlockNumber( iBlock );
	while ( b >= 0 && !model->blockInherits( model->getBlockIndex( b ), "NiAVObject" ) )
		b = model->getParent( b );
	if ( b < 0 )
		return false;

	iBlock = model->getBlockIndex( b );
	if ( !model->getIndex( iBlock, "Translation" ).isValid() )
		return false;

	gizmoBlock = iBlock;
	gizmoMode = mode;
	gizmoAxis = 0;
	gizmoPlane = 0;
	gizmoAxisLocal = false;
	gizmoTrackball = false;
	gizmoNum = QStringList() << QString() << QString() << QString();
	gizmoNumCur = 0;
	gizmoStartPos = mapFromGlobal( QCursor::pos() );
	gizmoOrigTrans = model->get<Vector3>( iBlock, "Translation" );
	gizmoOrigRot = model->get<Matrix>( iBlock, "Rotation" );
	gizmoOrigScale = model->get<float>( iBlock, "Scale" );

	// freeze the frame of reference for the whole gesture
	gizmoBasisM = gizmoBasis( iBlock );
	gizmoBasisOrig = gizmoBasisM;
	gizmoPivotWorld = gizmoPivotPoint( iBlock );
	int parentNum = model->getParent( b );
	Node * pn = ( parentNum >= 0 ) ? scene->getNode( model, model->getBlockIndex( parentNum ) ) : nullptr;
	if ( pn ) {
		Transform pt = pn->worldTrans();
		gizmoParentRot = pt.rotation;
		gizmoParentPos = pt.translation;
		gizmoParentScale = ( pt.scale != 0.0f ) ? pt.scale : 1.0f;
	} else {
		gizmoParentRot = Matrix();
		gizmoParentPos = Vector3();
		gizmoParentScale = 1.0f;
	}
	gizmoOrigWorldPos = gizmoParentPos + gizmoParentRot * gizmoOrigTrans * gizmoParentScale;

	// multi-selection: transform every selected node together (Blender). Nodes
	// whose ancestor is also selected are skipped so they are not moved twice.
	gizmoNodes.clear();
	auto addNode = [this]( int nb ) {
		// pinned bones are locked: never moved by a pose transform
		if ( poseMode && posePinned.contains( nb ) )
			return;
		QModelIndex ib = model->getBlockIndex( nb );
		if ( !model->getIndex( ib, "Translation" ).isValid() )
			return;
		for ( const auto & gn : gizmoNodes ) {
			if ( QModelIndex( gn.iBlock ) == ib )
				return;
		}
		GizmoNodeState st;
		st.iBlock = ib;
		st.origTrans = model->get<Vector3>( ib, "Translation" );
		st.origRot = model->get<Matrix>( ib, "Rotation" );
		st.origScale = model->get<float>( ib, "Scale" );
		int pn = model->getParent( nb );
		Node * p = ( pn >= 0 ) ? scene->getNode( model, model->getBlockIndex( pn ) ) : nullptr;
		if ( p ) {
			Transform pt = p->worldTrans();
			st.parentRot = pt.rotation;
			st.parentPos = pt.translation;
			st.parentScale = ( pt.scale != 0.0f ) ? pt.scale : 1.0f;
		}
		st.origWorldPos = st.parentPos + st.parentRot * st.origTrans * st.parentScale;
		gizmoNodes.append( st );
	};
	addNode( b );	// primary first
	{
		QSet<int> cand;
		cand.insert( b );
		for ( int sb : objSelection ) {
			int nb = sb;
			while ( nb >= 0 && !model->blockInherits( model->getBlockIndex( nb ), "NiAVObject" ) )
				nb = model->getParent( nb );
			if ( nb >= 0 )
				cand.insert( nb );
		}
		for ( int nb : cand ) {
			if ( nb == b )
				continue;
			bool ancestorSelected = false;
			for ( int pp = model->getParent( nb ); pp >= 0; pp = model->getParent( pp ) ) {
				if ( cand.contains( pp ) ) {
					ancestorSelected = true;
					break;
				}
			}
			if ( !ancestorSelected )
				addNode( nb );
		}
	}

	static const char * modeNames[4] = { "", "Move", "Rotate", "Scale" };
	emit gizmoStatus( tr( "%1 [%2]:  X/Y/Z axis (twice = local), Shift+X/Y/Z plane, MMB smart axis, R,R trackball, Ctrl snap (%3), Shift precise, LMB/Enter commit, Esc cancel" )
		.arg( QLatin1String( modeNames[mode] ), model->resolveString( iBlock, "Name" ) ).arg( gizmoSnapStep ) );

	// Blender: the modal gesture owns the mouse and keyboard for its whole
	// life, so the drag keeps working outside the viewport (over docks, other
	// windows) and X/Y/Z / typed values / Esc reach the modal even when the
	// block list has key focus
	gizmoWrapOffset = QPoint();
	setMouseGrabEnabled( true );
	setKeyboardGrabEnabled( true );

	return true;
}

//! Value of one typed part ("-" or "." alone parse as 0)
static float gizmoPartVal( const QStringList & parts, int i )
{
	if ( i < 0 || i >= parts.size() )
		return 0.0f;
	bool ok = false;
	float v = parts.at( i ).toFloat( &ok );
	return ok ? v : 0.0f;
}

bool GLView::gizmoNumActive() const
{
	for ( const QString & s : gizmoNum ) {
		if ( !s.isEmpty() )
			return true;
	}
	return false;
}

void GLView::gizmoUpdate( const QPoint & pos, Qt::KeyboardModifiers mods )
{
	if ( elemTransform ) {
		gizmoUpdateElement( pos, mods );
		return;
	}

	if ( !gizmoMode || !model || !gizmoBlock.isValid() )
		return;

	QModelIndex iBlock( gizmoBlock );
	float dx = pos.x() - gizmoStartPos.x();
	float dy = pos.y() - gizmoStartPos.y();
	const bool numeric = gizmoNumActive();
	// magnet toggle makes snapping the default; Ctrl inverts it (Blender)
	bool snap = ( ( ( mods & Qt::ControlModifier ) != 0 ) != snapDefaultOn ) && !numeric;
	// snapping only applies to the transform types enabled in the snap panel
	if ( snap && !( snapAffect & ( 1 << ( gizmoMode - 1 ) ) ) )
		snap = false;
	snapIndicator = false;	// re-set below when an element snap engages
	float precision = ( mods & Qt::ShiftModifier ) ? 0.2f : 1.0f;
	// Shift+Ctrl = fine snap increments (Blender)
	float snapFine = ( snap && ( mods & Qt::ShiftModifier ) ) ? 0.2f : 1.0f;

	// camera orientation in world space
	Matrix vm;
	vm.fromEuler( deg2rad( Rot[0] ), deg2rad( Rot[1] ), deg2rad( Rot[2] ) );
	Vector3 camRight( vm( 0, 0 ), vm( 0, 1 ), vm( 0, 2 ) );
	Vector3 camUp( vm( 1, 0 ), vm( 1, 1 ), vm( 1, 2 ) );
	Vector3 camFwd( vm( 2, 0 ), vm( 2, 1 ), vm( 2, 2 ) );

	QString status;

	// world-space position -> local translation relative to the (frozen) parent frame
	auto worldToLocalTrans = [this]( const Vector3 & w ) {
		return gizmoParentRot.inverted() * ( ( w - gizmoParentPos ) * ( 1.0f / gizmoParentScale ) );
	};

	if ( gizmoMode == 1 ) {
		float wpp = std::max( (float)Dist, 0.01f ) * 2.0f / std::max( height(), 1 ) * precision;
		Vector3 deltaWorld;

		if ( numeric ) {
			// typed offset: along the constraint axis, or X/Y/Z parts of the
			// active orientation (Tab cycles)
			if ( gizmoAxis == 0 ) {
				deltaWorld = gizmoBasisM * Vector3( gizmoPartVal( gizmoNum, 0 ),
					gizmoPartVal( gizmoNum, 1 ), gizmoPartVal( gizmoNum, 2 ) );
			} else {
				Vector3 unit;
				unit[gizmoAxis - 1] = 1.0f;
				deltaWorld = ( gizmoBasisM * unit ) * gizmoPartVal( gizmoNum, 0 );
			}
		} else if ( gizmoPlane > 0 ) {
			// plane constraint (Shift+X/Y/Z): view-plane delta with the excluded
			// axis component removed
			Vector3 ex;
			ex[gizmoPlane - 1] = 1.0f;
			Vector3 n = gizmoBasisM * ex;
			n.normalize();
			Vector3 d = camRight * ( dx * wpp ) + camUp * ( -dy * wpp );
			deltaWorld = d - n * Vector3::dotproduct( d, n );
		} else if ( gizmoAxis == 0 ) {
			deltaWorld = camRight * ( dx * wpp ) + camUp * ( -dy * wpp );
		} else {
			Vector3 unit;
			unit[gizmoAxis - 1] = 1.0f;
			Vector3 axis = gizmoBasisM * unit;
			float amount = ( dx * wpp ) * ( Vector3::dotproduct( camRight, axis ) >= 0 ? 1.0f : -1.0f )
			             + ( -dy * wpp ) * ( Vector3::dotproduct( camUp, axis ) >= 0 ? 1.0f : -1.0f );
			deltaWorld = axis * amount;
		}

		// element snapping: Ctrl + a vertex/edge/face snap target drops the node
		// onto the geometry under the mouse (the moved subtree is excluded)
		bool elemSnapped = false;
		if ( snap && snapTargetMode > 0 ) {
			SceneRayHit sh = raycastScene( QPointF( pos ), model->getBlockNumber( iBlock ) );
			if ( sh.shape ) {
				Transform swt = shapeRenderTrans( sh.shape );
				Vector3 target = swt * sh.hitLocal;
				const Triangle & tri = sh.shape->triangles.at( sh.tri );
				Vector3 va = sh.shape->verts.at( tri[0] );
				Vector3 vb = sh.shape->verts.at( tri[1] );
				Vector3 vc = sh.shape->verts.at( tri[2] );

				if ( snapTargetMode == 1 ) {
					float d0 = ( va - sh.hitLocal ).squaredLength();
					float d1 = ( vb - sh.hitLocal ).squaredLength();
					float d2 = ( vc - sh.hitLocal ).squaredLength();
					target = swt * ( d0 <= d1 && d0 <= d2 ? va : ( d1 <= d2 ? vb : vc ) );
				} else if ( snapTargetMode == 2 ) {
					auto closest = [&sh]( const Vector3 & a, const Vector3 & b ) {
						Vector3 d = b - a;
						float len2 = d.squaredLength();
						float t = ( len2 > 1.0e-12f )
						          ? std::min( std::max( Vector3::dotproduct( sh.hitLocal - a, d ) / len2, 0.0f ), 1.0f ) : 0.0f;
						return a + d * t;
					};
					Vector3 p01 = closest( va, vb ), p12 = closest( vb, vc ), p20 = closest( vc, va );
					float d01 = ( p01 - sh.hitLocal ).squaredLength();
					float d12 = ( p12 - sh.hitLocal ).squaredLength();
					float d20 = ( p20 - sh.hitLocal ).squaredLength();
					target = swt * ( d01 <= d12 && d01 <= d20 ? p01 : ( d12 <= d20 ? p12 : p20 ) );
				}

				// Snap Base: which part of the selection lands on the target
				Vector3 base = gizmoOrigWorldPos;	// active (primary node)
				if ( snapBase == 1 || snapBase == 2 ) {
					// center (bounds middle) / median of the moved node origins
					Vector3 mn = gizmoNodes.first().origWorldPos, mx = mn, sum;
					for ( const auto & st : gizmoNodes ) {
						sum += st.origWorldPos;
						for ( int c = 0; c < 3; c++ ) {
							mn[c] = std::min( mn[c], st.origWorldPos[c] );
							mx[c] = std::max( mx[c], st.origWorldPos[c] );
						}
					}
					base = ( snapBase == 1 ) ? ( mn + mx ) / 2.0f : sum / float( gizmoNodes.size() );
				} else if ( snapBase == 0 ) {
					float bd = 1.0e30f;
					for ( const auto & st : gizmoNodes ) {
						float d = ( st.origWorldPos - target ).squaredLength();
						if ( d < bd ) {
							bd = d;
							base = st.origWorldPos;
						}
					}
				}

				deltaWorld = target - base;
				// constrain the snap to the active axis / plane so an axis+snap
				// move only shifts along it (the snapped coordinate matches the
				// target, Blender), instead of dropping fully onto the target
				if ( gizmoAxis > 0 ) {
					Vector3 unit;
					unit[gizmoAxis - 1] = 1.0f;
					Vector3 saxis = gizmoBasisM * unit;
					saxis.normalize();
					deltaWorld = saxis * Vector3::dotproduct( deltaWorld, saxis );
				} else if ( gizmoPlane > 0 ) {
					Vector3 ex;
					ex[gizmoPlane - 1] = 1.0f;
					Vector3 snrm = gizmoBasisM * ex;
					snrm.normalize();
					deltaWorld = deltaWorld - snrm * Vector3::dotproduct( deltaWorld, snrm );
				}
				elemSnapped = true;
				snapIndicator = true;
				snapIndicatorPos = target;	// Blender: the marker sits on the snap target

				if ( snapAlignRot ) {
					// orient the node's +Z to the target face normal
					Vector3 n = Vector3::crossproduct( swt.rotation * ( vb - va ), swt.rotation * ( vc - va ) );
					n.normalize();
					Vector3 z( 0, 0, 1 );
					Vector3 axc = Vector3::crossproduct( z, n );
					float dz = std::min( std::max( Vector3::dotproduct( z, n ), -1.0f ), 1.0f );
					Matrix ar;
					if ( axc.length() > 1.0e-5f ) {
						axc.normalize();
						Quat qa;
						qa.fromAxisAngle( axc, std::acos( dz ) );
						ar.fromQuat( qa );
					} else if ( dz < 0.0f ) {
						Quat qa;
						qa.fromAxisAngle( Vector3( 1, 0, 0 ), float( M_PI ) );
						ar.fromQuat( qa );
					}
					model->set<Matrix>( iBlock, "Rotation", gizmoParentRot.inverted() * ar );
				}
			}
		}

		// grid stepping applies whenever snapping is on and no vertex/edge/face snap engaged (an unhit
		// element-snap move still grid-steps rather than doing nothing).
		if ( snap && snapTargetMode == 0 && !elemSnapped && gizmoSnapStep > 0 ) {
			float step = gizmoSnapStep * snapFine;
			Vector3 deltaBasis = gizmoBasisM.inverted() * deltaWorld;
			for ( int c = 0; c < 3; c++ )
				deltaBasis[c] = std::round( deltaBasis[c] / step ) * step;
			deltaWorld = gizmoBasisM * deltaBasis;
		}

		Vector3 nt = worldToLocalTrans( gizmoOrigWorldPos + deltaWorld );

		// effective world delta after snapping, derived from the primary node,
		// applied identically to every node of the multi-selection
		Vector3 effDelta = ( gizmoParentPos + gizmoParentRot * ( nt * gizmoParentScale ) ) - gizmoOrigWorldPos;
		gizmoLastParam = gizmoBasisM.inverted() * effDelta;
		for ( const auto & st : gizmoNodes ) {
			Vector3 w = st.origWorldPos + effDelta;
			model->set<Vector3>( QModelIndex( st.iBlock ), "Translation",
				st.parentRot.inverted() * ( ( w - st.parentPos ) * ( 1.0f / st.parentScale ) ) );
		}
		status = tr( "Move: %1, %2, %3" ).arg( nt[0], 0, 'f', 3 ).arg( nt[1], 0, 'f', 3 ).arg( nt[2], 0, 'f', 3 );
		if ( gizmoNodes.size() > 1 )
			status += tr( "  (%1 objects)" ).arg( gizmoNodes.size() );
	} else if ( gizmoMode == 2 ) {
		float rotStep = gizmoRotSnapDeg * snapFine;
		Matrix dr;

		if ( gizmoTrackball && !numeric ) {
			// R,R: trackball rotation around the camera right/up axes
			float ax = dy * 0.5f * precision;
			float ay = dx * 0.5f * precision;
			if ( snap && rotStep > 0.0f ) {
				ax = std::round( ax / rotStep ) * rotStep;
				ay = std::round( ay / rotStep ) * rotStep;
			}
			Quat q1, q2;
			q1.fromAxisAngle( camRight, deg2rad( ax ) );
			q2.fromAxisAngle( camUp, deg2rad( ay ) );
			Matrix m1, m2;
			m1.fromQuat( q1 );
			m2.fromQuat( q2 );
			dr = m2 * m1;
			gizmoLastParam = Vector3( ay, ax, 0 );
			gizmoLastRotAxis = camFwd;
			status = tr( "Trackball: %1°, %2°" ).arg( ay, 0, 'f', 1 ).arg( ax, 0, 'f', 1 );
		} else {
			float angle = numeric ? gizmoPartVal( gizmoNum, 0 ) : dx * 0.5f * precision;
			if ( snap && rotStep > 0.0f )
				angle = std::round( angle / rotStep ) * rotStep;

			Vector3 axis;
			if ( gizmoAxis == 0 ) {
				axis = camFwd;
			} else {
				Vector3 unit;
				unit[gizmoAxis - 1] = 1.0f;
				axis = gizmoBasisM * unit;
			}

			Quat q;
			q.fromAxisAngle( axis, deg2rad( angle ) );
			dr.fromQuat( q );

			gizmoLastParam = Vector3( angle, 0, 0 );
			gizmoLastRotAxis = axis;
			status = tr( "Rotate: %1°" ).arg( angle, 0, 'f', 1 );
		}

		// world delta rotation expressed in each node's parent frame, so it is
		// correct under rotated parents too; with a non-origin pivot the nodes
		// also orbit the shared pivot point
		for ( const auto & st : gizmoNodes ) {
			QModelIndex ib( st.iBlock );
			model->set<Matrix>( ib, "Rotation", st.parentRot.inverted() * dr * st.parentRot * st.origRot );
			if ( gizmoPivot != 0 ) {
				Vector3 newWorld = gizmoPivotWorld + dr * ( st.origWorldPos - gizmoPivotWorld );
				model->set<Vector3>( ib, "Translation",
					st.parentRot.inverted() * ( ( newWorld - st.parentPos ) * ( 1.0f / st.parentScale ) ) );
			}
		}
	} else if ( gizmoMode == 3 ) {
		float factor = numeric ? gizmoPartVal( gizmoNum, 0 ) : 1.0f + dx * 0.01f * precision;
		factor = std::max( factor, 0.001f );
		if ( snap ) {
			// Shift+Ctrl = fine snap (0.01 steps instead of 0.1)
			float ss = ( snapFine < 1.0f ) ? 100.0f : 10.0f;
			factor = std::max( std::round( factor * ss ) / ss, 0.01f );
		}

		gizmoLastParam = Vector3( factor, 0, 0 );
		for ( const auto & st : gizmoNodes ) {
			QModelIndex ib( st.iBlock );
			model->set<float>( ib, "Scale", st.origScale * factor );
			if ( gizmoPivot != 0 ) {
				Vector3 newWorld = gizmoPivotWorld + ( st.origWorldPos - gizmoPivotWorld ) * factor;
				model->set<Vector3>( ib, "Translation",
					st.parentRot.inverted() * ( ( newWorld - st.parentPos ) * ( 1.0f / st.parentScale ) ) );
			}
		}
		status = tr( "Scale: ×%1 (uniform; NIF scale is a single value)" ).arg( factor, 0, 'f', 2 );
	}

	static const char * axisNames[4] = { "view", "X", "Y", "Z" };
	if ( gizmoPlane > 0 )
		status += tr( "   [plane: exclude %1]" ).arg( QLatin1String( axisNames[gizmoPlane] ) );
	else
		status += tr( "   [axis: %1%2]" ).arg( QLatin1String( axisNames[gizmoAxis] ),
			gizmoAxisLocal ? tr( " (local)" ) : QString() );

	// show the snap state so it is obvious whether snapping is engaging
	static const char * snapNames[4] = { "grid", "vertex", "edge", "face" };
	if ( snap )
		status += tr( "   [snap: %1]" ).arg( QLatin1String( snapNames[std::min( std::max( snapTargetMode, 0 ), 3 )] ) );
	else
		status += tr( "   [snap: off - hold Ctrl or enable the magnet]" );

	if ( numeric ) {
		if ( gizmoMode == 1 && gizmoAxis == 0 ) {
			QStringList shown;
			for ( int i = 0; i < 3; i++ ) {
				QString s = gizmoNum.value( i );
				if ( s.isEmpty() )
					s = QStringLiteral( "0" );
				if ( i == gizmoNumCur )
					s = QStringLiteral( "[" ) + s + QStringLiteral( "]" );
				shown << s;
			}
			status += tr( "   typed: %1  (Tab = next component)" ).arg( shown.join( QLatin1String( ", " ) ) );
		} else {
			status += tr( "   typed: %1" ).arg( gizmoNum.value( 0 ) );
		}
	}

	emit gizmoStatus( status );

	update();
}

//! Batches a per-vertex ChangeValueCommand push loop.
struct TlCommandBatch {
	NifModel * nif;
	QSet<int> shapes;
	explicit TlCommandBatch( NifModel * m ) : nif( m )
	{
		if ( nif )
			nif->setState( BaseModel::Processing );
	}
	void touch( int shapeBlock ) { shapes << shapeBlock; }
	~TlCommandBatch()
	{
		if ( !nif )
			return;
		nif->restoreState();
		for ( int b : std::as_const( shapes ) ) {
			QModelIndex i = nif->getBlockIndex( b );
			if ( i.isValid() )
				nif->dataChanged( i, i );
		}
	}
};

void GLView::gizmoEnd( bool commit )
{
	gizmoHandleDrag = false;

	if ( elemTransform ) {
		gizmoEndElement( commit );
		return;
	}

	if ( !gizmoMode )
		return;

	QModelIndex iBlock( gizmoBlock );
	int mode = gizmoMode;
	gizmoMode = 0;
	setMouseGrabEnabled( false );	// the gesture owned the mouse + keyboard
	setKeyboardGrabEnabled( false );
	emit gizmoStatus( QString() );

	if ( !model || !iBlock.isValid() ) {
		return;
	}

	// capture the dragged values, restore originals, then re-apply through the
	// undo stack - for every node of the multi-selection
	if ( gizmoNodes.isEmpty() ) {
		GizmoNodeState st;
		st.iBlock = iBlock;
		st.origTrans = gizmoOrigTrans;
		st.origRot = gizmoOrigRot;
		st.origScale = gizmoOrigScale;
		gizmoNodes.append( st );
	}

	QVector<Vector3> newTransV( gizmoNodes.size() );
	QVector<Matrix> newRotV( gizmoNodes.size() );
	QVector<float> newScaleV( gizmoNodes.size() );
	for ( int k = 0; k < gizmoNodes.size(); k++ ) {
		QModelIndex ib( gizmoNodes.at( k ).iBlock );
		newTransV[k] = model->get<Vector3>( ib, "Translation" );
		newRotV[k] = model->get<Matrix>( ib, "Rotation" );
		newScaleV[k] = model->get<float>( ib, "Scale" );
		model->set<Vector3>( ib, "Translation", gizmoNodes.at( k ).origTrans );
		model->set<Matrix>( ib, "Rotation", gizmoNodes.at( k ).origRot );
		model->set<float>( ib, "Scale", gizmoNodes.at( k ).origScale );
	}
	Vector3 newTrans = newTransV.value( 0, gizmoOrigTrans );
	Matrix newRot = newRotV.value( 0, gizmoOrigRot );
	float newScale = newScaleV.value( 0, gizmoOrigScale );

	if ( commit ) {
		ChangeValueCommand::createTransaction();
		auto pushTyped = [this]( const QModelIndex & ib, const char * fieldName, auto newVal ) {
			QModelIndex iField = model->getIndex( ib, fieldName );
			if ( !iField.isValid() )
				return;
			QModelIndex vIdx = iField.sibling( iField.row(), NifModel::ValueCol );
			const NifItem * item = static_cast<const NifItem *>( vIdx.internalPointer() );
			if ( !item )
				return;
			NifValue oldVal = item->value();
			NifValue nv = oldVal;
			if ( nv.set( newVal, model, item ) )
				model->undoStack->push( new ChangeValueCommand( vIdx, oldVal, nv, model->itemName( iField ), model ) );
		};

		// pivot-relative rotate/scale moves Translation too, so commit whatever changed
		for ( int k = 0; k < gizmoNodes.size(); k++ ) {
			QModelIndex ib( gizmoNodes.at( k ).iBlock );
			if ( !ib.isValid() )
				continue;
			if ( !( newTransV.at( k ) == gizmoNodes.at( k ).origTrans ) )
				pushTyped( ib, "Translation", newTransV.at( k ) );
			if ( !( newRotV.at( k ) == gizmoNodes.at( k ).origRot ) )
				pushTyped( ib, "Rotation", newRotV.at( k ) );
			if ( newScaleV.at( k ) != gizmoNodes.at( k ).origScale )
				pushTyped( ib, "Scale", newScaleV.at( k ) );
		}

		if ( gizmoAutoKey )
			emit transformCommitted( model->getBlockNumber( iBlock ) );

		// freeze the gesture frame for the redo panel
		lastGestureElement = false;
		lastGizmoMode = mode;
		lastGizmoAxis = gizmoAxis;
		lastGizmoOrient = gizmoOrient;
		lastGizmoBlock = iBlock;
		lastBasis = gizmoBasisM;
		lastPivot = gizmoPivotWorld;
		lastParentRot = gizmoParentRot;
		lastParentPos = gizmoParentPos;
		lastParentScale = gizmoParentScale;
		lastOrigWorldPos = gizmoOrigWorldPos;
		lastOrigTrans = gizmoOrigTrans;
		lastOrigRot = gizmoOrigRot;
		lastOrigScale = gizmoOrigScale;
		lastUndoIndex = model->undoStack ? model->undoStack->index() : -1;
		emit transformGesture( mode, gizmoAxis, gizmoLastParam );
	}

	update();
}

//! Per-shape resolution cache for tlVertexValueIndex. getIndex(name) is an uncached linear scan with a string
//! compare per sibling — two of them per call made the per-vertex loops pay O(fields) name scans per vertex.
struct TlVertexFieldCache {
	QModelIndex iVData;	// BSTriShape "Vertex Data" (invalid on legacy meshes)
	QModelIndex iVerts;	// legacy NiTriShapeData "Vertices"
	int fieldRow = -1;	// row of "Vertex" inside a Vertex Data element
	int shapeBlock = -2;	// which shape the cache is resolved for
};

static QModelIndex tlVertexValueIndex( NifModel * model, const QModelIndex & iShape, int vi );
static QModelIndex tlVertexValueIndex( NifModel * model, const QModelIndex & iShape, int vi,
	TlVertexFieldCache & cache );
static void tlPushPositionCommands( NifModel * model, const QModelIndex & iShape,
	const QVector<QPair<int, Vector3>> & targets );

bool GLView::gizmoReapplyElement( const Vector3 & param, int axisOverride )
{
	if ( !model || !model->undoStack || !lastElemMode || lastElemVerts.isEmpty() )
		return false;
	if ( model->undoStack->index() != lastUndoIndex )
		return false;	// stale: something else touched the undo stack
	int axis = ( axisOverride >= 0 ) ? axisOverride : lastElemAxis;

	// undo the committed edit, then re-apply the same gesture with new params
	model->undoStack->undo();

	QHash<int, Transform> xf;
	auto toLocal = [&]( int shape, const Vector3 & w ) {
		if ( !xf.contains( shape ) ) {
			Node * n = scene->getNode( model, model->getBlockIndex( shape ) );
			xf.insert( shape, n ? shapeRenderTrans( n ) : Transform() );
		}
		Transform wt = xf.value( shape );
		float sc = ( wt.scale != 0.0f ) ? wt.scale : 1.0f;
		return wt.rotation.inverted() * ( ( w - wt.translation ) * ( 1.0f / sc ) );
	};

	Matrix dr;
	if ( lastElemMode == 2 ) {
		Vector3 rax;
		if ( axis == 0 ) {
			Matrix vm;
			vm.fromEuler( deg2rad( Rot[0] ), deg2rad( Rot[1] ), deg2rad( Rot[2] ) );
			rax = Vector3( vm( 2, 0 ), vm( 2, 1 ), vm( 2, 2 ) );
		} else {
			rax[axis - 1] = 1.0f;
		}
		Quat q;
		q.fromAxisAngle( rax, deg2rad( param[0] ) );
		dr.fromQuat( q );
	}

	ChangeValueCommand::createTransaction();
	{
		TlCommandBatch batch( model );
		TlVertexFieldCache fieldCache;
		for ( const ElemVert & ev : lastElemVerts ) {
			Vector3 w;
			if ( lastElemMode == 1 ) {
				Vector3 d = param;
				if ( axis > 0 ) { float a = d[axis - 1]; d = Vector3(); d[axis - 1] = a; }
				w = ev.origWorld + d;
			} else if ( lastElemMode == 2 ) {
				w = lastElemPivot + dr * ( ev.origWorld - lastElemPivot );
			} else {
				Vector3 rel = ev.origWorld - lastElemPivot;
				if ( axis > 0 ) rel[axis - 1] *= param[0]; else rel = rel * param[0];
				w = lastElemPivot + rel;
			}
			QModelIndex iShape = model->getBlockIndex( ev.shape );
			QModelIndex vIdx = tlVertexValueIndex( model, iShape, ev.idx, fieldCache );
			const NifItem * item = vIdx.isValid() ? static_cast<const NifItem *>( vIdx.internalPointer() ) : nullptr;
			if ( !item )
				continue;
			Vector3 cageLocal = toLocal( ev.shape, w );
			Vector3 local;
			Shape * shape = shapeForBlock( ev.shape );
			if ( !shape || !editVertexRawLocal( shape, ev.idx, cageLocal, local ) )
				continue;
			NifValue oldVal = item->value();
			NifValue newVal = oldVal;
			if ( item->hasValueType( NifValue::tHalfVector3 ) )
				newVal.set<HalfVector3>( HalfVector3( local ), model, item );
			else
				newVal.set<Vector3>( local, model, item );
			if ( !( oldVal == newVal ) ) {
				model->undoStack->push( new ChangeValueCommand( vIdx, oldVal, newVal, tr( "Vertex" ), model ) );
				batch.touch( ev.shape );
			}
		}
	}
	lastElemAxis = axis;
	lastUndoIndex = model->undoStack->index();
	modelChanged();
	update();
	return true;
}

bool GLView::gizmoReapply( const Vector3 & param, int axisOverride, int orientOverride )
{
	if ( lastGestureElement )
		return gizmoReapplyElement( param, axisOverride );
	if ( !model || !model->undoStack || !lastGizmoMode || !lastGizmoBlock.isValid() )
		return false;
	// the gesture is stale once anything else touches the undo stack
	if ( model->undoStack->index() != lastUndoIndex )
		return false;

	QModelIndex iBlock( lastGizmoBlock );

	// the operator panel can re-express the gesture on another axis or in
	// another orientation; recompute the frozen basis / rotation axis then
	bool reframed = false;
	if ( orientOverride >= 0 && orientOverride != lastGizmoOrient ) {
		lastBasis = gizmoBasisFor( iBlock, orientOverride );
		lastGizmoOrient = orientOverride;
		reframed = true;
	}
	if ( axisOverride >= 0 && axisOverride != lastGizmoAxis ) {
		lastGizmoAxis = axisOverride;
		reframed = true;
	}
	if ( reframed && lastGizmoMode == 2 ) {
		if ( lastGizmoAxis == 0 ) {
			// view axis: the camera forward direction
			Matrix vm;
			vm.fromEuler( deg2rad( Rot[0] ), deg2rad( Rot[1] ), deg2rad( Rot[2] ) );
			gizmoLastRotAxis = Vector3( vm( 2, 0 ), vm( 2, 1 ), vm( 2, 2 ) );
		} else {
			Vector3 unit;
			unit[lastGizmoAxis - 1] = 1.0f;
			gizmoLastRotAxis = lastBasis * unit;
		}
	}

	// revert the previous commit (one merged transaction), then re-apply
	model->undoStack->undo();

	auto worldToLocal = [this]( const Vector3 & w ) {
		return lastParentRot.inverted() * ( ( w - lastParentPos ) * ( 1.0f / lastParentScale ) );
	};

	Vector3 newTrans = lastOrigTrans;
	Matrix newRot = lastOrigRot;
	float newScale = lastOrigScale;

	if ( lastGizmoMode == 1 ) {
		newTrans = worldToLocal( lastOrigWorldPos + lastBasis * param );
		gizmoLastParam = param;
	} else if ( lastGizmoMode == 2 ) {
		Quat q;
		q.fromAxisAngle( gizmoLastRotAxis, deg2rad( param[0] ) );
		Matrix dr;
		dr.fromQuat( q );
		newRot = lastParentRot.inverted() * dr * lastParentRot * lastOrigRot;
		Vector3 newWorld = lastPivot + dr * ( lastOrigWorldPos - lastPivot );
		newTrans = worldToLocal( newWorld );
		gizmoLastParam = Vector3( param[0], 0, 0 );
	} else if ( lastGizmoMode == 3 ) {
		float factor = std::max( param[0], 0.001f );
		newScale = lastOrigScale * factor;
		Vector3 newWorld = lastPivot + ( lastOrigWorldPos - lastPivot ) * factor;
		newTrans = worldToLocal( newWorld );
		gizmoLastParam = Vector3( factor, 0, 0 );
	}

	ChangeValueCommand::createTransaction();
	auto pushTyped = [this, &iBlock]( const char * fieldName, auto newVal ) {
		QModelIndex iField = model->getIndex( iBlock, fieldName );
		if ( !iField.isValid() )
			return;
		QModelIndex vIdx = iField.sibling( iField.row(), NifModel::ValueCol );
		const NifItem * item = static_cast<const NifItem *>( vIdx.internalPointer() );
		if ( !item )
			return;
		NifValue oldVal = item->value();
		NifValue nv = oldVal;
		if ( nv.set( newVal, model, item ) )
			model->undoStack->push( new ChangeValueCommand( vIdx, oldVal, nv, model->itemName( iField ), model ) );
	};

	if ( !( newTrans == lastOrigTrans ) )
		pushTyped( "Translation", newTrans );
	if ( !( newRot == lastOrigRot ) )
		pushTyped( "Rotation", newRot );
	if ( newScale != lastOrigScale )
		pushTyped( "Scale", newScale );

	lastUndoIndex = model->undoStack->index();

	if ( gizmoAutoKey )
		emit transformCommitted( model->getBlockNumber( iBlock ) );

	update();
	return true;
}

/*
 *  Element reference picking, 3D cursor, snapping
 */

//! Möller-Trumbore ray/triangle intersection
static bool tlRayTri( const Vector3 & ro, const Vector3 & rd,
	const Vector3 & a, const Vector3 & b, const Vector3 & c, float & tOut )
{
	Vector3 e1 = b - a;
	Vector3 e2 = c - a;
	Vector3 p = Vector3::crossproduct( rd, e2 );
	float det = Vector3::dotproduct( e1, p );
	if ( std::fabs( det ) < 1.0e-9f )
		return false;
	float inv = 1.0f / det;
	Vector3 s = ro - a;
	float u = Vector3::dotproduct( s, p ) * inv;
	if ( u < -1.0e-4f || u > 1.0001f )
		return false;
	Vector3 q = Vector3::crossproduct( s, e1 );
	float v = Vector3::dotproduct( rd, q ) * inv;
	if ( v < -1.0e-4f || u + v > 1.0001f )
		return false;
	float t = Vector3::dotproduct( e2, q ) * inv;
	if ( t <= 1.0e-5f )
		return false;
	tOut = t;
	return true;
}

void GLView::mouseRayWorld( const QPointF & pos, Vector3 & origin, Vector3 & dir ) const
{
	Transform vt = viewTransform();
	Matrix ri = vt.rotation.inverted();
	float ww = std::max( (float)width(), 1.0f ), hh = std::max( (float)height(), 1.0f );

	if ( perspectiveMode || view == ViewWalk ) {
		float tanF = float( std::tan( ( cfg.fov / Zoom ) / 360.0 * M_PI ) );
		Vector3 dc( ( 2.0f * float( pos.x() ) / ww - 1.0f ) * tanF * float( aspect ),
		            ( 1.0f - 2.0f * float( pos.y() ) / hh ) * tanF, -1.0f );
		origin = ri * ( Vector3() - vt.translation );
		dir = ri * dc;
	} else {
		float h2 = float( Dist / Zoom );
		float w2 = h2 * float( aspect );
		Vector3 pc( ( 2.0f * float( pos.x() ) / ww - 1.0f ) * w2,
		            ( 1.0f - 2.0f * float( pos.y() ) / hh ) * h2, 0.0f );
		origin = ri * ( pc - vt.translation );
		dir = ri * Vector3( 0, 0, -1 );
	}
	dir.normalize();
}

Transform GLView::shapeRenderTrans( Node * n ) const
{
	// viewTrans() = scene->view * (billboard-adjusted world); undo the camera
	// to recover the world transform actually used to draw the mesh
	return scene->view.inverted() * n->viewTrans();
}

Vector3 GLView::editVertexLocal( Shape * shape, int vertexIndex ) const
{
	if ( !shape || vertexIndex < 0 || vertexIndex >= shape->verts.size() )
		return Vector3();
	const Vector3 raw = shape->verts.at( vertexIndex );
	return editDeformedCageActive() ? shape->skinVertex( vertexIndex, raw ) : raw;
}

bool GLView::evaluatedVertexWorld( int shapeBlock, int vertexIndex, Vector3 & world ) const
{
	Shape * shape = shapeForBlock( shapeBlock );
	if ( !shape || vertexIndex < 0 || vertexIndex >= shape->verts.size() )
		return false;
	world = shapeRenderTrans( shape ) * shape->skinVertex( vertexIndex, shape->verts.at( vertexIndex ) );
	return true;
}

bool GLView::editVertexRawLocal( Shape * shape, int vertexIndex,
	const Vector3 & cageLocal, Vector3 & rawLocal ) const
{
	if ( !shape || vertexIndex < 0 || vertexIndex >= shape->verts.size() )
		return false;
	if ( !editDeformedCageActive() ) {
		rawLocal = cageLocal;
		return true;
	}
	return shape->unskinVertex( vertexIndex, cageLocal, rawLocal );
}

void GLView::refreshPickedElementPositions()
{
	// drop picks whose elements no longer exist (an in-place topology undo
	// shrinks the arrays under a live selection)
	for ( int i = pickedElems.size() - 1; i >= 0; i-- ) {
		const PickedElement & pe = pickedElems.at( i );
		Shape * shape = shapeForBlock( pe.shapeBlock );
		if ( !shape )
			continue;	// scene not rebuilt yet: judged on the next refresh
		const int nv = shape->verts.size();
		bool ok = true;
		if ( pe.type == 1 )
			ok = ( pe.e0 >= 0 && pe.e0 < nv );
		else if ( pe.type == 2 )
			ok = ( pe.e0 >= 0 && pe.e0 < nv && pe.e1 >= 0 && pe.e1 < nv );
		else if ( pe.type == 3 )
			ok = ( pe.e0 >= 0 && pe.e0 < shape->triangles.size() );
		if ( !ok )
			pickedElems.removeAt( i );
	}
	for ( PickedElement & pe : pickedElems ) {
		Shape * shape = shapeForBlock( pe.shapeBlock );
		if ( !shape )
			continue;
		Transform wt = shapeRenderTrans( shape );
		const int nv = shape->verts.size();
		if ( pe.type == 1 && pe.e0 >= 0 && pe.e0 < nv ) {
			pe.worldPos = wt * editVertexLocal( shape, pe.e0 );
			pe.wA = pe.wB = pe.wC = pe.worldPos;
		} else if ( pe.type == 2 && pe.e0 >= 0 && pe.e0 < nv && pe.e1 >= 0 && pe.e1 < nv ) {
			pe.wA = wt * editVertexLocal( shape, pe.e0 );
			pe.wB = wt * editVertexLocal( shape, pe.e1 );
			pe.wC = pe.wA;
			pe.worldPos = ( pe.wA + pe.wB ) * 0.5f;
		} else if ( pe.type == 3 && pe.e0 >= 0 && pe.e0 < shape->triangles.size() ) {
			const Triangle & tri = shape->triangles.at( pe.e0 );
			if ( tri[0] >= nv || tri[1] >= nv || tri[2] >= nv )
				continue;
			pe.wA = wt * editVertexLocal( shape, tri[0] );
			pe.wB = wt * editVertexLocal( shape, tri[1] );
			pe.wC = wt * editVertexLocal( shape, tri[2] );
			pe.worldPos = ( pe.wA + pe.wB + pe.wC ) * ( 1.0f / 3.0f );
		}
	}
}

void GLView::setEditDeformedCage( bool enabled )
{
	if ( editDeformedCage == enabled )
		return;
	if ( elemTransform )
		gizmoEndElement( false );
	editDeformedCage = enabled;
	QSettings().setValue( "GLView/Edit/DeformedCage", enabled );
	if ( editMode && scene ) {
		const bool evaluated = riggingWeightPaintMode || vertexPaintMode || segmentPaintMode || editDeformedCage;
		scene->options.setFlag( Scene::DoSkinning, evaluated );
		for ( int block : editShapeBlocks ) {
			if ( Shape * shape = shapeForBlock( block ) )
				shape->updateBoneTransforms();
		}
		refreshPickedElementPositions();
		doCompile = 1;
	}
	emit editDeformedCageChanged( enabled );
	if ( editMode && !riggingWeightPaintMode && !vertexPaintMode && !segmentPaintMode )
		emit gizmoStatus( enabled
			? tr( "Edit Mode - Deformed Cage (evaluated game/skinned position)" )
			: tr( "Edit Mode - Raw Bind Position" ) );
	update();
}

GLView::SceneRayHit GLView::raycastScene( const QPointF & pos, int excludeBlock, const QSet<int> * onlyShapes ) const
{
	SceneRayHit hit;
	if ( !model || !scene )
		return hit;

	Vector3 ro, rd;
	mouseRayWorld( pos, ro, rd );

	for ( Shape * s : scene->shapes ) {
		if ( !s || s->isHidden() || s->verts.isEmpty() || s->triangles.isEmpty() )
			continue;

		if ( onlyShapes && !onlyShapes->contains( s->id() ) )
			continue;

		if ( excludeBlock >= 0 ) {
			// skip the transformed node and its subtree
			int b = s->id();
			while ( b >= 0 && b != excludeBlock )
				b = model->getParent( b );
			if ( b == excludeBlock )
				continue;
		}

		Transform wt = shapeRenderTrans( s );
		float sc = ( wt.scale != 0.0f ) ? wt.scale : 1.0f;
		Matrix ri = wt.rotation.inverted();
		Vector3 lo = ri * ( ( ro - wt.translation ) * ( 1.0f / sc ) );
		Vector3 ld = ri * rd;
		ld.normalize();

		// hidden edit-mode triangles are not pickable (Blender H)
		const QSet<int> * hidT = nullptr;
		if ( editMode ) {
			auto ith = editHiddenTris.constFind( s->id() );
			if ( ith != editHiddenTris.constEnd() && !ith->isEmpty() )
				hidT = &( *ith );
		}

		for ( int i = 0; i < s->triangles.size(); i++ ) {
			if ( hidT && hidT->contains( i ) )
				continue;
			const Triangle & tri = s->triangles.at( i );
			if ( tri[0] >= s->verts.size() || tri[1] >= s->verts.size() || tri[2] >= s->verts.size() )
				continue;
			float t = 0;
			if ( tlRayTri( lo, ld, editVertexLocal( s, tri[0] ), editVertexLocal( s, tri[1] ),
				 editVertexLocal( s, tri[2] ), t ) ) {
				float worldT = t * sc;
				if ( worldT < hit.dist ) {
					hit.dist = worldT;
					hit.shape = s;
					hit.tri = i;
					hit.hitLocal = lo + ld * t;
				}
			}
		}
	}
	return hit;
}

void GLView::drawObjectOutlines()
{
	float dpr = float( devicePixelRatioF() );

	// Pure-Vulkan path (vkedovl): GPU stencil silhouette outline (bit 0x80, zero internal wireframe)
	if ( scene && scene->vkEdOvlActive ) {
		const bool cpuSkin = scene->hasOption( Scene::DoSkinning );
		for ( int b : objSelection ) {
			QVector<Shape *> shs;
			for ( Shape * s : scene->shapes ) {
				if ( !s || s->isHidden() || s->verts.isEmpty() || s->triangles.isEmpty() )
					continue;
				int p = s->id();
				while ( p >= 0 && p != b )
					p = model->getParent( p );
				if ( p != b )
					continue;
				shs.append( s );
			}
			if ( shs.isEmpty() )
				continue;

			bool transforming = false;
			if ( gizmoMode ) {
				for ( const auto & st : gizmoNodes ) {
					if ( model->getBlockNumber( QModelIndex( st.iBlock ) ) == b ) {
						transforming = true;
						break;
					}
				}
			}
			const FloatVector4 outlineColor = transforming
				? FloatVector4( 1.0f, 1.0f, 1.0f, 1.0f )
				: b == objActive ? FloatVector4( 1.0f, 0.616f, 0.0f, 1.0f )	// #FF9D00
				: FloatVector4( 1.0f, 0.447f, 0.0f, 1.0f );				// #FF7200
			const auto toU8 = []( float f ) -> std::uint32_t {
				return std::uint32_t( std::lround( std::clamp( f, 0.0f, 1.0f ) * 255.0f ) );
			};
			const std::uint32_t rgba = toU8( outlineColor[0] )
				| ( toU8( outlineColor[1] ) << 8 )
				| ( toU8( outlineColor[2] ) << 16 )
				| ( toU8( outlineColor[3] ) << 24 );

			std::vector<WwVkPresent::EdOvlVert> triVerts;
			std::size_t totalTris = 0;
			for ( Shape * shape : shs )
				totalTris += std::size_t( shape->triangles.size() );
			triVerts.reserve( totalTris * 3u );

			for ( Shape * shape : shs ) {
				const int nv = shape->verts.size();
				const Transform mv = shape->viewTrans();
				const bool skinned = cpuSkin && shape->wwGpuSkinned();
				QVector<Vector3> vv( nv );
				for ( int i = 0; i < nv; i++ ) {
					const Vector3 pLocal = skinned ? shape->skinVertex( i, shape->verts.at( i ) ) : shape->verts.at( i );
					vv[i] = mv * pLocal;
				}
				for ( const Triangle & t : shape->triangles ) {
					if ( t[0] >= nv || t[1] >= nv || t[2] >= nv )
						continue;
					for ( int k = 0; k < 3; k++ ) {
						const Vector3 & p = vv[t[k]];
						triVerts.push_back( WwVkPresent::EdOvlVert { p[0], p[1], p[2], rgba } );
					}
				}
			}
			if ( !triVerts.empty() )
				WwVkPresent::edOvlPushOutline( triVerts.data(), triVerts.size(), 1.8f * dpr );
		}
		return;
	}

	glEnable( GL_STENCIL_TEST );
	glStencilMask( 0xFF );
	glDisable( GL_DEPTH_TEST );	// the outline shows around the whole object
	glDepthMask( GL_FALSE );

	for ( int b : objSelection ) {
		// All shapes in the selected object's subtree form one silhouette. Use
		// each Shape's own cached vertex/index buffer: its outline shaders apply
		// the same GPU bone transforms as the normal skinned mesh draw.
		QVector<Shape *> shs;
		for ( Shape * s : scene->shapes ) {
			if ( !s || s->isHidden() || s->verts.isEmpty() || s->triangles.isEmpty() )
				continue;
			int p = s->id();
			while ( p >= 0 && p != b )
				p = model->getParent( p );
			if ( p != b )
				continue;
			shs.append( s );
		}
		if ( shs.isEmpty() )
			continue;

		// white while a transform gesture is running on this object (Blender)
		bool transforming = false;
		if ( gizmoMode ) {
			for ( const auto & st : gizmoNodes ) {
				if ( model->getBlockNumber( QModelIndex( st.iBlock ) ) == b ) {
					transforming = true;
					break;
				}
			}
		}

		// pass 1: mark the object's screen area in the stencil buffer
		glClear( GL_STENCIL_BUFFER_BIT );
		glStencilFunc( GL_ALWAYS, 1, 0xFF );
		glStencilOp( GL_KEEP, GL_KEEP, GL_REPLACE );
		glColorMask( GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE );
		glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
		for ( Shape * shape : shs ) {
			if ( shape->bindShape() )
				shape->drawTriangles( 0, shape->triangles.size(), FloatVector4( 0.0f, 0.0f, 0.0f, 1.0f ) );
		}
		glColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );

		// pass 2: thick wireframe clipped to OUTSIDE the stencil = silhouette
		glStencilFunc( GL_EQUAL, 0, 0xFF );
		glStencilOp( GL_KEEP, GL_KEEP, GL_KEEP );
		FloatVector4 outlineColor = transforming
			? FloatVector4( 1.0f, 1.0f, 1.0f, 1.0f )
			: b == objActive ? FloatVector4( 1.0f, 0.616f, 0.0f, 1.0f )	// #FF9D00
			: FloatVector4( 1.0f, 0.447f, 0.0f, 1.0f );				// #FF7200
		for ( Shape * shape : shs ) {
			if ( shape->bindShape() )
				shape->drawWireframe( outlineColor, 3.2f * dpr );
		}
	}

	glDisable( GL_STENCIL_TEST );
	glEnable( GL_DEPTH_TEST );
	glDepthMask( GL_TRUE );
}

void GLView::hideSelectedElements()
{
	if ( !editMode || pickedElems.isEmpty() )
		return;

	for ( const auto & pe : pickedElems ) {
		Shape * s = shapeForBlock( pe.shapeBlock );
		if ( !s )
			continue;
		invalidateOverlayCaches();
		QSet<int> & hid = editHiddenTris[pe.shapeBlock];
		for ( int ti = 0; ti < s->triangles.size(); ti++ ) {
			const Triangle & t = s->triangles.at( ti );
			bool h = false;
			if ( pe.type == 1 ) {
				h = ( t[0] == pe.e0 || t[1] == pe.e0 || t[2] == pe.e0 );
			} else if ( pe.type == 2 ) {
				bool a = ( t[0] == pe.e0 || t[1] == pe.e0 || t[2] == pe.e0 );
				bool b = ( t[0] == pe.e1 || t[1] == pe.e1 || t[2] == pe.e1 );
				h = a && b;
			} else {
				h = ( ti == pe.e0 );
			}
			if ( h )
				hid.insert( ti );
		}
	}

	pickedElems.clear();	// hidden geometry is deselected, like Blender
	scene->hiddenTris = editHiddenTris;
	emit gizmoStatus( tr( "Hidden selected elements  (Alt+H to unhide)" ) );
	update();
}

void GLView::unhideAllElements()
{
	editHiddenTris.clear();
	scene->hiddenTris.clear();
	invalidateOverlayCaches();
	update();
}

void GLView::isolateSelected()
{
	if ( !model || !scene )
		return;

	if ( editMode ) {
		if ( pickedElems.isEmpty() ) {
			emit gizmoStatus( tr( "Select geometry before isolating it" ) );
			return;
		}
		const QHash<int, QSet<int>> selectedVertices = pickedVertexRefs();
		for ( int block : editShapeBlocks ) {
			Shape * shape = shapeForBlock( block );
			if ( !shape )
				continue;
			const QSet<int> keep = selectedVertices.value( block );
			invalidateOverlayCaches();
			QSet<int> & hidden = editHiddenTris[block];
			for ( int triangle = 0; triangle < shape->triangles.size(); triangle++ ) {
				const Triangle & t = shape->triangles.at( triangle );
				// Hiding unselected vertices in Blender also hides any face that
				// needs one of those vertices. The same rule naturally covers
				// edge and face selections through pickedVertexRefs().
				if ( !keep.contains( t[0] ) || !keep.contains( t[1] ) || !keep.contains( t[2] ) )
					hidden.insert( triangle );
			}
		}
		scene->hiddenTris = editHiddenTris;
		emit gizmoStatus( tr( "Isolated selected geometry  (Restore All to reveal everything)" ) );
		update();
		return;
	}

	if ( objSelection.isEmpty() ) {
		emit gizmoStatus( tr( "Select one or more objects before isolating them" ) );
		return;
	}

	// Preserve selected objects, their descendants, and the ancestor chain
	// needed to reach them. Every unrelated NiAVObject can be hidden safely.
	QSet<int> relevant;
	for ( int selected : objSelection ) {
		for ( int p = selected; p >= 0; p = model->getParent( p ) )
			relevant.insert( p );
		for ( int b = 0; b < model->getBlockCount(); b++ ) {
			for ( int p = b; p >= 0; p = model->getParent( p ) ) {
				if ( p == selected ) {
					relevant.insert( b );
					break;
				}
			}
		}
	}
	soloMode = false;
	scene->soloNode = -1;
	scene->hiddenNodes.clear();
	for ( int b = 0; b < model->getBlockCount(); b++ ) {
		QModelIndex block = model->getBlockIndex( b );
		if ( model->blockInherits( block, "NiAVObject" ) && !relevant.contains( b ) )
			scene->hiddenNodes.insert( b );
	}
	updateDimmedBlocks();
	emit gizmoStatus( tr( "Isolated %1 selected object(s)" ).arg( objSelection.size() ) );
	update();
}

void GLView::isolatePrimary()
{
	if ( !model || !scene )
		return;
	int primary = editMode ? editShapeBlock : objActive;
	if ( primary < 0 && scene->currentBlock.isValid() ) {
		primary = model->getBlockNumber( QModelIndex( scene->currentBlock ) );
		while ( primary >= 0 && !model->blockInherits( model->getBlockIndex( primary ), "NiAVObject" ) )
			primary = model->getParent( primary );
	}
	if ( primary < 0 ) {
		emit gizmoStatus( tr( "No primary object is selected" ) );
		return;
	}

	// A primary is one subtree, so the scene's explicit isolation slot is both
	// cheaper and more exact than building a hidden-node set for every sibling.
	soloMode = false;
	scene->hiddenNodes.clear();
	updateDimmedBlocks();
	scene->soloNode = primary;
	scene->invalidateBounds();
	emit gizmoStatus( tr( "Isolated primary object %1" ).arg( primary ) );
	update();
}

void GLView::hideSecondarySelection()
{
	if ( !model || !scene )
		return;
	int primary = editMode ? editShapeBlock : objActive;
	int hidden = 0;
	for ( int block : objSelection ) {
		if ( block != primary && model->blockInherits( model->getBlockIndex( block ), "NiAVObject" ) ) {
			scene->hiddenNodes.insert( block );
			hidden++;
		}
	}
	if ( hidden <= 0 ) {
		emit gizmoStatus( tr( "No secondary selected objects to hide" ) );
		return;
	}
	updateDimmedBlocks();
	emit gizmoStatus( tr( "Hid %1 secondary selected object(s)" ).arg( hidden ) );
	update();
}

void GLView::restoreAllVisibility()
{
	if ( !scene )
		return;
	soloMode = false;
	scene->soloNode = -1;
	editHiddenTris.clear();
	scene->hiddenTris.clear();
	scene->hiddenNodes.clear();
	invalidateOverlayCaches();
	updateDimmedBlocks();
	emit gizmoStatus( tr( "Restored all hidden geometry and objects" ) );
	update();
}

Vector3 GLView::pickedMedian() const
{
	Vector3 m;
	if ( pickedElems.isEmpty() )
		return m;
	int n = 0;
	for ( const auto & pe : pickedElems ) {
		// recompute from live vertex data so the pivot tracks billboards /
		// animation as the camera moves, instead of the cached pick position
		Shape * s = shapeForBlock( pe.shapeBlock );
		if ( s ) {
			Transform wt = shapeRenderTrans( s );
			int nv = s->verts.size();
			if ( pe.type == 1 && pe.e0 < nv ) {
				m += wt * editVertexLocal( s, pe.e0 );
				n++;
				continue;
			} else if ( pe.type == 2 && pe.e0 < nv && pe.e1 < nv ) {
				m += ( wt * editVertexLocal( s, pe.e0 ) + wt * editVertexLocal( s, pe.e1 ) ) * 0.5f;
				n++;
				continue;
			} else if ( pe.type == 3 && pe.e0 >= 0 && pe.e0 < s->triangles.size() ) {
				const Triangle & t = s->triangles.at( pe.e0 );
				if ( t[0] < nv && t[1] < nv && t[2] < nv ) {
					m += ( wt * editVertexLocal( s, t[0] ) + wt * editVertexLocal( s, t[1] )
						+ wt * editVertexLocal( s, t[2] ) ) / 3.0f;
					n++;
					continue;
				}
			}
		}
		m += pe.worldPos;	// fallback to cached
		n++;
	}
	return ( n > 0 ) ? ( m / float( n ) ) : m;
}

float GLView::nearestScreenVertex( const QPointF & pos, float radius,
	const QSet<int> * only, PickedElement & out ) const
{
	out = PickedElement();
	float best = radius;
	// occlusion test: a vertex hidden behind opaque geometry is not pickable (Blender picks front-most; X-ray
	// mode deliberately picks through).
	auto visible = [this, only]( const Vector3 & wv, const QPointF & sp ) {
		if ( !scene || scene->xRay )
			return true;
		Vector3 rayO, rayD;
		mouseRayWorld( sp, rayO, rayD );
		SceneRayHit hit = raycastScene( sp, -1, only );
		if ( !hit.shape )
			return true;
		const float tVert = Vector3::dotproduct( wv - rayO, rayD );
		return !( hit.dist < tVert * 0.999f - 0.01f );
	};
	for ( Shape * s : scene->shapes ) {
		if ( !s || s->isHidden() )
			continue;
		if ( only && !only->contains( s->id() ) )
			continue;
		Transform wt = shapeRenderTrans( s );
		for ( int i = 0; i < s->verts.size(); i++ ) {
			QPointF sp;
			Vector3 wv = wt * editVertexLocal( s, i );
			if ( !worldToScreen( wv, sp ) )
				continue;
			float d = float( std::hypot( sp.x() - pos.x(), sp.y() - pos.y() ) );
			if ( d < best && visible( wv, sp ) ) {
				best = d;
				out.shapeBlock = s->id();
				out.type = 1;
				out.e0 = i;
				out.e1 = -1;
				out.worldPos = wv;
				out.wA = out.wB = out.wC = wv;
			}
		}
	}
	return best;
}

bool GLView::pickElementUnder( const QPointF & pos, PickedElement & pe ) const
{
	// in edit mode restrict picks to the mesh(es) being edited
	const QSet<int> * only = ( editMode && !editShapeBlocks.isEmpty() ) ? &editShapeBlocks : nullptr;
	SceneRayHit hit = raycastScene( pos, -1, only );
	pe = PickedElement();

	if ( hit.shape ) {
		Shape * s = hit.shape;
		Transform wt = shapeRenderTrans( s );
		const Triangle & tri = s->triangles.at( hit.tri );
		Vector3 va = editVertexLocal( s, tri[0] ), vb = editVertexLocal( s, tri[1] );
		Vector3 vc = editVertexLocal( s, tri[2] );

		pe.shapeBlock = s->id();
		pe.wA = wt * va;
		pe.wB = wt * vb;
		pe.wC = wt * vc;

		// choose the element type among the enabled modes (bitmask) by cursor
		// proximity, Blender-style: vertex, then edge, then face
		int mode = 0;
		{
			QPointF sa, sb, sc;
			bool oka = worldToScreen( pe.wA, sa ), okb = worldToScreen( pe.wB, sb ), okc = worldToScreen( pe.wC, sc );
			float dv = 1.0e9f;
			if ( oka ) dv = std::min( dv, float( std::hypot( sa.x() - pos.x(), sa.y() - pos.y() ) ) );
			if ( okb ) dv = std::min( dv, float( std::hypot( sb.x() - pos.x(), sb.y() - pos.y() ) ) );
			if ( okc ) dv = std::min( dv, float( std::hypot( sc.x() - pos.x(), sc.y() - pos.y() ) ) );
			float de = 1.0e9f;
			if ( oka && okb ) de = std::min( de, tlPtSegDist( pos, sa, sb ) );
			if ( okb && okc ) de = std::min( de, tlPtSegDist( pos, sb, sc ) );
			if ( okc && oka ) de = std::min( de, tlPtSegDist( pos, sc, sa ) );

			if ( ( pickMode & 1 ) && dv < 11.0f )
				mode = 1;
			else if ( ( pickMode & 2 ) && de < 8.0f )
				mode = 2;
			else if ( pickMode & 4 )
				mode = 3;
			else if ( pickMode & 1 )
				mode = 1;
			else if ( pickMode & 2 )
				mode = 2;
			else
				mode = 3;
		}
		pe.type = mode;

		if ( mode == 1 ) {
			// nearest corner of the hit triangle
			float d0 = ( va - hit.hitLocal ).squaredLength();
			float d1 = ( vb - hit.hitLocal ).squaredLength();
			float d2 = ( vc - hit.hitLocal ).squaredLength();
			int corner = ( d0 <= d1 && d0 <= d2 ) ? 0 : ( d1 <= d2 ? 1 : 2 );
			pe.e0 = tri[corner];
			pe.worldPos = wt * editVertexLocal( s, pe.e0 );
			pe.wA = pe.wB = pe.wC = pe.worldPos;
			// a floating vertex (extruded spur) in front of this surface never
			// raycasts — prefer it when it is closer to the cursor on screen
			QPointF cs;
			const float cornerDist = worldToScreen( pe.worldPos, cs )
				? float( std::hypot( cs.x() - pos.x(), cs.y() - pos.y() ) ) : 1.0e9f;
			PickedElement freeVert;
			const float freeDist = nearestScreenVertex( pos, std::min( cornerDist, 11.0f ), only, freeVert );
			if ( freeVert.shapeBlock >= 0 && freeDist < cornerDist )
				pe = freeVert;
		} else if ( mode == 2 ) {
			// nearest edge of the hit triangle
			auto edgeDist = [&hit]( const Vector3 & a, const Vector3 & b ) {
				Vector3 d = b - a;
				float len2 = d.squaredLength();
				float t = ( len2 > 1.0e-12f )
				          ? std::min( std::max( Vector3::dotproduct( hit.hitLocal - a, d ) / len2, 0.0f ), 1.0f ) : 0.0f;
				return ( a + d * t - hit.hitLocal ).squaredLength();
			};
			float d01 = edgeDist( va, vb ), d12 = edgeDist( vb, vc ), d20 = edgeDist( vc, va );
			int ea, eb;
			if ( d01 <= d12 && d01 <= d20 ) {
				ea = tri[0]; eb = tri[1];
			} else if ( d12 <= d20 ) {
				ea = tri[1]; eb = tri[2];
			} else {
				ea = tri[2]; eb = tri[0];
			}
			pe.e0 = std::min( ea, eb );
			pe.e1 = std::max( ea, eb );
			pe.wA = wt * editVertexLocal( s, pe.e0 );
			pe.wB = wt * editVertexLocal( s, pe.e1 );
			pe.wC = pe.wA;
			pe.worldPos = ( pe.wA + pe.wB ) / 2.0f;
		} else {
			pe.e0 = hit.tri;
			pe.worldPos = ( pe.wA + pe.wB + pe.wC ) / 3.0f;
			Vector3 n = Vector3::crossproduct( pe.wB - pe.wA, pe.wC - pe.wA );
			n.normalize();
			pe.worldNormal = n;
		}
	} else if ( pickMode & 1 ) {
		// off-surface: nearest vertex by screen distance (restricted in edit mode)
		nearestScreenVertex( pos, 12.0f, only, pe );
		if ( pe.shapeBlock < 0 )
			return false;
	} else {
		return false;
	}

	return true;
}

bool GLView::pickElementAt( const QPointF & pos, bool additive )
{
	PickedElement pe;
	if ( !pickElementUnder( pos, pe ) )
		return false;
	recordSelection();

	// picking one half of a marked quad picks the whole quad (both tris)
	PickedElement partner;
	if ( pe.type == 3 ) {
		const int tj = quadPartnerTri( pe.shapeBlock, pe.e0 );
		Shape * s = ( tj >= 0 ) ? shapeForBlock( pe.shapeBlock ) : nullptr;
		if ( s && tj < s->triangles.size() ) {
			const Triangle & t = s->triangles.at( tj );
			Transform wt = shapeRenderTrans( s );
			partner.shapeBlock = pe.shapeBlock;
			partner.type = 3;
			partner.e0 = tj;
			partner.wA = wt * editVertexLocal( s, t[0] );
			partner.wB = wt * editVertexLocal( s, t[1] );
			partner.wC = wt * editVertexLocal( s, t[2] );
			partner.worldPos = ( partner.wA + partner.wB + partner.wC ) / 3.0f;
			Vector3 n = Vector3::crossproduct( partner.wB - partner.wA, partner.wC - partner.wA );
			n.normalize();
			partner.worldNormal = n;
		}
	}
	const bool havePartner = ( partner.shapeBlock >= 0 );

	if ( additive ) {
		int at = pickedElems.indexOf( pe );
		if ( at >= 0 ) {
			pickedElems.remove( at );
			if ( havePartner ) {
				int pat = pickedElems.indexOf( partner );
				if ( pat >= 0 )
					pickedElems.remove( pat );
			}
		} else {
			if ( havePartner && pickedElems.indexOf( partner ) < 0 )
				pickedElems.append( partner );
			pickedElems.append( pe );
		}
	} else {
		pickedElems.clear();
		if ( havePartner )
			pickedElems.append( partner );
		pickedElems.append( pe );
	}

	update();
	return true;
}

bool GLView::pickPathSelect( const QPointF & pos )
{
	// nothing to path from: behave like a plain extend
	if ( pickedElems.isEmpty() )
		return pickElementAt( pos, true );

	PickedElement target;
	if ( !pickElementUnder( pos, target ) )
		return false;
	recordSelection();

	const PickedElement active = pickedElems.constLast();
	Shape * s = shapeForBlock( target.shapeBlock );
	if ( active.shapeBlock != target.shapeBlock || active.type != target.type
		|| !s || s->triangles.isEmpty() ) {
		// no path across shapes or element types: just extend
		if ( pickedElems.indexOf( target ) < 0 )
			pickedElems.append( target );
		update();
		return true;
	}

	int nv = s->verts.size();
	Transform wt = shapeRenderTrans( s );
	auto appendElem = [this]( const PickedElement & pe ) {
		int at = pickedElems.indexOf( pe );
		if ( at >= 0 )
			pickedElems.remove( at );	// re-append so the path end becomes active
		pickedElems.append( pe );
	};
	auto vertexElem = [&]( int vi ) {
		PickedElement pe;
		pe.shapeBlock = target.shapeBlock;
		pe.type = 1;
		pe.e0 = vi;
		pe.worldPos = wt * editVertexLocal( s, vi );
		pe.wA = pe.wB = pe.wC = pe.worldPos;
		return pe;
	};
	auto edgeElem = [&]( int a, int b ) {
		PickedElement pe;
		pe.shapeBlock = target.shapeBlock;
		pe.type = 2;
		pe.e0 = std::min( a, b );
		pe.e1 = std::max( a, b );
		pe.wA = wt * editVertexLocal( s, pe.e0 );
		pe.wB = wt * editVertexLocal( s, pe.e1 );
		pe.wC = pe.wA;
		pe.worldPos = ( pe.wA + pe.wB ) / 2.0f;
		return pe;
	};

	if ( target.type == 3 ) {
		// face path: BFS over triangles connected by shared edges
		QHash<QPair<int, int>, QVector<int>> etris;
		for ( int ti = 0; ti < s->triangles.size(); ti++ ) {
			const Triangle & t = s->triangles.at( ti );
			if ( t[0] >= nv || t[1] >= nv || t[2] >= nv )
				continue;
			for ( int e = 0; e < 3; e++ ) {
				int a = t[e], b = t[( e + 1 ) % 3];
				etris[qMakePair( std::min( a, b ), std::max( a, b ) )].append( ti );
			}
		}
		QHash<int, int> prev;
		prev.insert( active.e0, active.e0 );
		QList<int> queue{ active.e0 };
		while ( !queue.isEmpty() && !prev.contains( target.e0 ) ) {
			int ti = queue.takeFirst();
			const Triangle & t = s->triangles.at( ti );
			for ( int e = 0; e < 3; e++ ) {
				int a = t[e], b = t[( e + 1 ) % 3];
				for ( int nb : etris.value( qMakePair( std::min( a, b ), std::max( a, b ) ) ) ) {
					if ( !prev.contains( nb ) ) {
						prev.insert( nb, ti );
						queue.append( nb );
					}
				}
			}
		}
		if ( prev.contains( target.e0 ) ) {
			QVector<int> path;
			for ( int ti = target.e0; ti != active.e0; ti = prev.value( ti ) )
				path.prepend( ti );
			for ( int ti : path ) {
				const Triangle & t = s->triangles.at( ti );
				PickedElement pe;
				pe.shapeBlock = target.shapeBlock;
				pe.type = 3;
				pe.e0 = ti;
				pe.wA = wt * editVertexLocal( s, t[0] );
				pe.wB = wt * editVertexLocal( s, t[1] );
				pe.wC = wt * editVertexLocal( s, t[2] );
				pe.worldPos = ( pe.wA + pe.wB + pe.wC ) / 3.0f;
				Vector3 n = Vector3::crossproduct( pe.wB - pe.wA, pe.wC - pe.wA );
				n.normalize();
				pe.worldNormal = n;
				appendElem( pe );
			}
		} else {
			appendElem( target );
		}
		update();
		return true;
	}

	// vertex / edge path: BFS over the vertex-edge graph
	QHash<int, QVector<int>> adj;
	for ( const Triangle & t : s->triangles ) {
		if ( t[0] >= nv || t[1] >= nv || t[2] >= nv )
			continue;
		for ( int e = 0; e < 3; e++ ) {
			int a = t[e], b = t[( e + 1 ) % 3];
			adj[a].append( b );
			adj[b].append( a );
		}
	}

	QHash<int, int> prev;
	QList<int> queue;
	QSet<int> goals;
	if ( target.type == 1 ) {
		prev.insert( active.e0, active.e0 );
		queue.append( active.e0 );
		goals.insert( target.e0 );
	} else {
		// both endpoints of the active edge seed the search; stop at either
		// endpoint of the target edge
		prev.insert( active.e0, active.e0 );
		prev.insert( active.e1, active.e1 );
		queue << active.e0 << active.e1;
		goals << target.e0 << target.e1;
	}

	int reached = -1;
	while ( !queue.isEmpty() && reached < 0 ) {
		int v = queue.takeFirst();
		if ( goals.contains( v ) ) {
			reached = v;
			break;
		}
		for ( int nb : adj.value( v ) ) {
			if ( !prev.contains( nb ) ) {
				prev.insert( nb, v );
				queue.append( nb );
			}
		}
	}

	if ( reached < 0 ) {
		appendElem( target );	// disconnected: just extend
		update();
		return true;
	}

	// walk the predecessor chain back from the reached goal to the seed
	QVector<int> path;
	for ( int v = reached; ; v = prev.value( v ) ) {
		path.prepend( v );
		if ( prev.value( v ) == v )
			break;
	}

	if ( target.type == 1 ) {
		for ( int vi : path )
			appendElem( vertexElem( vi ) );
		appendElem( vertexElem( target.e0 ) );
	} else {
		for ( int i = 0; i + 1 < path.size(); i++ )
			appendElem( edgeElem( path.at( i ), path.at( i + 1 ) ) );
		appendElem( edgeElem( target.e0, target.e1 ) );
	}

	update();
	return true;
}

void GLView::placeCursor( const QPointF & pos )
{
	SceneRayHit hit = raycastScene( pos );
	if ( hit.shape ) {
		Transform wt = shapeRenderTrans( hit.shape );
		cursorPos = wt * hit.hitLocal;
	} else {
		Vector3 ro, rd;
		mouseRayWorld( pos, ro, rd );
		cursorPos = ro + rd * float( Dist * 2 );
	}
	update();
}

bool GLView::snapBlockWorldPos( int b, const Vector3 & worldPos )
{
	if ( !model || b < 0 )
		return false;
	QModelIndex iBlock = model->getBlockIndex( b );
	QModelIndex iField = model->getIndex( iBlock, "Translation" );
	if ( !iField.isValid() )
		return false;

	// world position -> local translation under the parent
	Matrix pr;
	Vector3 pp;
	float ps = 1.0f;
	int parentNum = model->getParent( b );
	Node * pn = ( parentNum >= 0 ) ? scene->getNode( model, model->getBlockIndex( parentNum ) ) : nullptr;
	if ( pn ) {
		Transform pt = pn->worldTrans();
		pr = pt.rotation;
		pp = pt.translation;
		ps = ( pt.scale != 0.0f ) ? pt.scale : 1.0f;
	}
	Vector3 nt = pr.inverted() * ( ( worldPos - pp ) * ( 1.0f / ps ) );

	QModelIndex vIdx = iField.sibling( iField.row(), NifModel::ValueCol );
	const NifItem * item = static_cast<const NifItem *>( vIdx.internalPointer() );
	if ( !item )
		return false;
	NifValue oldVal = item->value();
	NifValue nv = oldVal;
	if ( nv.set( nt, model, item ) )
		model->undoStack->push( new ChangeValueCommand( vIdx, oldVal, nv, model->itemName( iField ), model ) );
	update();
	return true;
}

void GLView::snapNodeToCursor()
{
	if ( !model || !scene->currentBlock.isValid() )
		return;

	int b = model->getBlockNumber( QModelIndex( scene->currentBlock ) );
	while ( b >= 0 && !model->blockInherits( model->getBlockIndex( b ), "NiAVObject" ) )
		b = model->getParent( b );
	if ( b < 0 )
		return;

	ChangeValueCommand::createTransaction();
	snapBlockWorldPos( b, cursorPos );
}

QHash<int, QSet<int>> GLView::pickedVertexRefs() const
{
	// collect target vertices per shape (faces/edges contribute their corners)
	QHash<int, QSet<int>> byShape;
	for ( const auto & pe : pickedElems ) {
		if ( pe.shapeBlock < 0 )
			continue;
		if ( pe.type == 1 ) {
			byShape[pe.shapeBlock].insert( pe.e0 );
		} else if ( pe.type == 2 ) {
			byShape[pe.shapeBlock].insert( pe.e0 );
			byShape[pe.shapeBlock].insert( pe.e1 );
		} else if ( pe.type == 3 ) {
			Node * n = scene->getNode( model, model->getBlockIndex( pe.shapeBlock ) );
			Shape * s = static_cast<Shape *>( n );
			if ( s && pe.e0 >= 0 && pe.e0 < s->triangles.size() ) {
				const Triangle & tri = s->triangles.at( pe.e0 );
				byShape[pe.shapeBlock].insert( tri[0] );
				byShape[pe.shapeBlock].insert( tri[1] );
				byShape[pe.shapeBlock].insert( tri[2] );
			}
		}
	}
	return byShape;
}

void GLView::movePickedVertsToCursor()
{
	if ( !model || pickedElems.isEmpty() || !model->undoStack )
		return;

	QHash<int, QSet<int>> byShape = pickedVertexRefs();
	if ( byShape.isEmpty() )
		return;

	// Value-level undo (merged ChangeValueCommands via tlPushPositionCommands, which also batches signals and
	// memoizes the field lookups) instead of a whole-model snapshot — this op only writes vertex positions,
	// and the snapshot serialized the entire file twice and reloaded it on Ctrl+Z.
	ChangeValueCommand::createTransaction();
	model->undoStack->beginMacro( tr( "Move vertices to 3D cursor" ) );
	for ( auto it = byShape.constBegin(); it != byShape.constEnd(); it++ ) {
		QModelIndex iShape = model->getBlockIndex( it.key() );
		Node * n = scene->getNode( model, iShape );
		Shape * shape = shapeForBlock( it.key() );
		if ( !n || !shape )
			continue;
		Transform wt = shapeRenderTrans( n );
		float sc = ( wt.scale != 0.0f ) ? wt.scale : 1.0f;
		Vector3 local = wt.rotation.inverted() * ( ( cursorPos - wt.translation ) * ( 1.0f / sc ) );

		QVector<QPair<int, Vector3>> targets;
		targets.reserve( it.value().size() );
		for ( int vi : it.value() ) {
			Vector3 rawLocal;
			if ( editVertexRawLocal( shape, vi, local, rawLocal ) )
				targets.append( qMakePair( vi, rawLocal ) );
		}
		tlPushPositionCommands( model, iShape, targets );
	}
	model->undoStack->endMacro();

	pickedElems.clear();
	modelChanged();	// rebuild the shape display lists
}

//! Read one vertex's stored (local) position from a shape block
static bool tlGetVertexLocal( NifModel * model, const QModelIndex & iShape, int vi, Vector3 & out )
{
	QModelIndex iVData = model->getIndex( iShape, "Vertex Data" );
	if ( iVData.isValid() && vi >= 0 && vi < model->rowCount( iVData ) ) {
		QModelIndex iv = model->getIndex( model->getIndex( iVData, vi ), "Vertex" );
		if ( iv.isValid() ) {
			out = model->get<Vector3>( iv );
			return true;
		}
	}
	QModelIndex iVerts = model->getIndex( model->getBlockIndex( model->getLink( iShape, "Data" ) ), "Vertices" );
	if ( !iVerts.isValid() )
		iVerts = model->getIndex( iShape, "Vertices" );
	if ( iVerts.isValid() && vi >= 0 && vi < model->rowCount( iVerts ) ) {
		out = model->get<Vector3>( model->getIndex( iVerts, vi ) );
		return true;
	}
	return false;
}

//! Write one vertex's stored (local) position to a shape block
static void tlSetVertexLocal( NifModel * model, const QModelIndex & iShape, int vi, const Vector3 & local )
{
	QModelIndex iVData = model->getIndex( iShape, "Vertex Data" );
	if ( iVData.isValid() && vi >= 0 && vi < model->rowCount( iVData ) ) {
		QModelIndex iv = model->getIndex( model->getIndex( iVData, vi ), "Vertex" );
		if ( iv.isValid() ) {
			// FO4 stores vertices as half-precision; set<Vector3> would be rejected
			const NifItem * item = static_cast<const NifItem *>( iv.internalPointer() );
			if ( item && item->hasValueType( NifValue::tHalfVector3 ) )
				model->set<HalfVector3>( iv, HalfVector3( local ) );
			else
				model->set<Vector3>( iv, local );
		}
		return;
	}
	QModelIndex iVerts = model->getIndex( model->getBlockIndex( model->getLink( iShape, "Data" ) ), "Vertices" );
	if ( !iVerts.isValid() )
		iVerts = model->getIndex( iShape, "Vertices" );
	if ( iVerts.isValid() && vi >= 0 && vi < model->rowCount( iVerts ) )
		model->set<Vector3>( model->getIndex( iVerts, vi ), local );
}

int GLView::mirrorPartnerOf( int shapeBlock, int vi ) const
{
	Shape * s = shapeForBlock( shapeBlock );
	if ( !s || vi < 0 || vi >= s->verts.size() )
		return -1;
	auto it = mirrorPairCache.constFind( shapeBlock );
	if ( it != mirrorPairCache.constEnd() && it->first == s->verts.size() )
		return it->second.value( vi, -1 );

	// build: spatial hash of the positions, then pair each vertex with the
	// nearest X-negated match within tolerance (27-cell probe so grid
	// boundaries cannot hide a partner); center-line verts pair with nobody
	const float tol = 1.0e-3f;
	auto cellKey = []( int x, int y, int z ) {
		return ( quint64( quint32( x ) ) * 73856093ULL )
			^ ( quint64( quint32( y ) ) * 19349663ULL )
			^ ( quint64( quint32( z ) ) * 83492791ULL );
	};
	auto cellOf = [tol]( float v ) { return int( std::floor( v / ( tol * 2.0f ) ) ); };
	QHash<quint64, QVector<int>> buckets;
	const int nv = s->verts.size();
	for ( int i = 0; i < nv; i++ ) {
		const Vector3 & p = s->verts.at( i );
		buckets[cellKey( cellOf( p[0] ), cellOf( p[1] ), cellOf( p[2] ) )].append( i );
	}
	QHash<int, int> pairs;
	const int ax = qBound( 0, mirrorAxis, 2 );
	for ( int i = 0; i < nv; i++ ) {
		const Vector3 & p = s->verts.at( i );
		if ( std::fabs( p[ax] ) <= tol )
			continue;
		Vector3 m = p;
		m[ax] = -m[ax];   // mirror across the chosen axis plane
		int best = -1;
		float bestD = tol;
		const int cx = cellOf( m[0] ), cy = cellOf( m[1] ), cz = cellOf( m[2] );
		for ( int ox = -1; ox <= 1; ox++ ) {
			for ( int oy = -1; oy <= 1; oy++ ) {
				for ( int oz = -1; oz <= 1; oz++ ) {
					auto bIt = buckets.constFind( cellKey( cx + ox, cy + oy, cz + oz ) );
					if ( bIt == buckets.constEnd() )
						continue;
					for ( int j : *bIt ) {
						if ( j == i )
							continue;
						const float d = ( s->verts.at( j ) - m ).length();
						if ( d < bestD ) {
							bestD = d;
							best = j;
						}
					}
				}
			}
		}
		if ( best >= 0 )
			pairs.insert( i, best );
	}
	QPair<int, QHash<int, int>> & slot = mirrorPairCache[shapeBlock];
	slot.first = nv;
	slot.second = pairs;
	return slot.second.value( vi, -1 );
}

int GLView::proportionalSelfTestForTest( bool & falloffMonotonic )
{
	falloffMonotonic = false;
	if ( !model )
		return -1;
	// biggest editable shape
	int sb = -1, best = -1;
	for ( int b = 0; b < model->getBlockCount(); b++ ) {
		if ( !isEditableMesh( model->getBlockIndex( b ) ) )
			continue;
		int nv = model->get<int>( model->getBlockIndex( b ), "Num Vertices" );
		if ( nv > best ) { best = nv; sb = b; }
	}
	if ( sb < 0 )
		return -1;
	scene->currentBlock = model->getBlockIndex( sb );
	scene->currentIndex = scene->currentBlock;
	setEditMode( true );
	if ( !editMode )
		return -1;

	// pick a central vertex
	Shape * shape = shapeForBlock( sb );
	if ( !shape || shape->verts.isEmpty() )
		return -1;
	pickedElems.clear();
	PickedElement pe;
	pe.shapeBlock = sb;
	pe.type = 1;
	pe.e0 = shape->verts.size() / 2;
	pickedElems.append( pe );
	pickMode = 1;

	proportionalEdit = true;
	proportionalFalloff = 0;   // Smooth
	proportionalRadius = 0.0f; // auto
	if ( !gizmoBeginElement( 1 ) )
		return -1;

	// count neighbours (falloff < 1) and check nearer => higher weight
	const Vector3 sel = elemVerts.isEmpty() ? Vector3() : elemVerts.first().origWorld;
	int neighbours = 0;
	float nearD = 1e30f, farD = -1.0f, nearW = 0, farW = 1;
	for ( const auto & ev : elemVerts ) {
		if ( ev.falloff >= 0.999f )
			continue;
		neighbours++;
		float d = ( ev.origWorld - sel ).length();
		if ( d < nearD ) { nearD = d; nearW = ev.falloff; }
		if ( d > farD ) { farD = d; farW = ev.falloff; }
	}
	falloffMonotonic = ( neighbours < 2 ) || ( nearW >= farW );

	// cancel the gesture cleanly and leave edit mode
	gizmoMode = 0;
	elemTransform = false;
	elemVerts.clear();
	pickedElems.clear();
	proportionalEdit = false;
	setEditMode( false );
	return neighbours;
}

float GLView::proportionalWeight( float d, float radius, int vseed ) const
{
	if ( radius <= 0.0f || d >= radius )
		return 0.0f;
	const float x = 1.0f - d / radius;   // 1 at centre, 0 at the edge
	switch ( proportionalFalloff ) {
	case 1: return std::sqrt( qMax( 0.0f, 2.0f * x - x * x ) );  // Sphere
	case 2: return std::sqrt( x );                              // Root
	case 3: return x * ( 2.0f - x );                            // Inverse Square
	case 4: return x * x;                                       // Sharp
	case 5: return x;                                           // Linear
	case 6: return 1.0f;                                        // Constant
	case 7: {                                                   // Random
		quint32 h = quint32( vseed ) * 2654435761u; h ^= h >> 15;
		return x * ( float( h & 0xffff ) / 65535.0f );
	}
	default: return x * x * ( 3.0f - 2.0f * x );                // Smooth (smoothstep)
	}
}

float GLView::proportionalEffectiveRadius() const
{
	if ( proportionalRadius > 0.0f )
		return proportionalRadius;
	// auto: a fraction of the edited shapes' bounding radius
	float best = 0.0f;
	for ( int sb : editShapeBlocks ) {
		if ( Shape * s = shapeForBlock( sb ) )
			best = qMax( best, s->bounds().radius );
	}
	return ( best > 0.0f ) ? best * 0.25f : 10.0f;
}

bool GLView::gizmoBeginElement( int mode )
{
	if ( !model || pickedElems.isEmpty() )
		return false;

	QHash<int, QSet<int>> byShape = pickedVertexRefs();
	if ( byShape.isEmpty() )
		return false;

	elemVerts.clear();
	for ( auto it = byShape.constBegin(); it != byShape.constEnd(); it++ ) {
		QModelIndex iShape = model->getBlockIndex( it.key() );
		Node * n = scene->getNode( model, iShape );
		Shape * shape = shapeForBlock( it.key() );
		if ( !n || !shape )
			continue;
		Transform wt = shapeRenderTrans( n );
		for ( int vi : it.value() ) {
			Vector3 local;
			if ( !tlGetVertexLocal( model, iShape, vi, local ) )
				continue;
			ElemVert ev;
			ev.shape = it.key();
			ev.idx = vi;
			ev.origLocal = local;
			ev.origWorld = wt * ( editDeformedCageActive() ? shape->skinVertex( vi, local ) : local );
			ev.currentLocal = local;
			elemVerts.append( ev );
		}
	}
	if ( elemVerts.isEmpty() )
		return false;

	// pivot: 3D cursor if selected, otherwise the median of the picked verts
	if ( gizmoPivot == 3 ) {
		elemPivot = cursorPos;
	} else {
		Vector3 m;
		for ( const auto & ev : elemVerts )
			m += ev.origWorld;
		elemPivot = m / float( elemVerts.size() );
	}

	// Proportional editing: unselected vertices within the radius of a selected
	// vertex join the gesture as followers with a falloff weight (< 1), so the
	// transform spreads smoothly. Excluded from the pivot (computed above).
	if ( proportionalEdit ) {
		const float radius = proportionalEffectiveRadius();
		QSet<quint64> selected;
		for ( const auto & ev : elemVerts )
			selected.insert( ( quint64( quint32( ev.shape ) ) << 32 ) | quint32( ev.idx ) );
		// per-shape original selected-world positions, to measure distance
		QHash<int, QVector<Vector3>> selWorldByShape;
		for ( const auto & ev : elemVerts )
			selWorldByShape[ev.shape].append( ev.origWorld );

		const int nDirect = elemVerts.size();
		for ( int sb : editShapeBlocks ) {
			Shape * shape = shapeForBlock( sb );
			QModelIndex iShape = model->getBlockIndex( sb );
			Node * n = scene->getNode( model, iShape );
			if ( !shape || !n )
				continue;
			auto sw = selWorldByShape.constFind( sb );
			if ( sw == selWorldByShape.constEnd() )
				continue;   // no selection on this shape → nothing spreads here
			Transform wt = shapeRenderTrans( n );
			const int nv = shape->verts.size();
			for ( int vi = 0; vi < nv; vi++ ) {
				if ( selected.contains( ( quint64( quint32( sb ) ) << 32 ) | quint32( vi ) ) )
					continue;
				Vector3 local;
				if ( !tlGetVertexLocal( model, iShape, vi, local ) )
					continue;
				Vector3 w = wt * ( editDeformedCageActive() ? shape->skinVertex( vi, local ) : local );
				// nearest selected vertex on this shape
				float dmin = 1.0e30f;
				for ( const Vector3 & p : sw.value() )
					dmin = qMin( dmin, ( w - p ).length() );
				if ( dmin >= radius )
					continue;
				float fw = proportionalWeight( dmin, radius, vi );
				if ( fw <= 1.0e-4f )
					continue;
				ElemVert ev;
				ev.shape = sb;
				ev.idx = vi;
				ev.origLocal = local;
				ev.origWorld = w;
				ev.currentLocal = local;
				ev.falloff = fw;
				elemVerts.append( ev );
			}
		}
		Q_UNUSED( nDirect );
	}

	// X-mirror: unselected mirror partners join the gesture as FOLLOWERS —
	// they take the X-negated local of their source each update, and are
	// excluded from the pivot and from the direct transform
	if ( mirrorEditing ) {
		QSet<quint64> inGesture;
		for ( const auto & ev : elemVerts )
			inGesture.insert( ( quint64( quint32( ev.shape ) ) << 32 ) | quint32( ev.idx ) );
		const int nSrc = elemVerts.size();
		for ( int i = 0; i < nSrc; i++ ) {
			const ElemVert src = elemVerts.at( i );
			const int mi = mirrorPartnerOf( src.shape, src.idx );
			if ( mi < 0 )
				continue;
			const quint64 key = ( quint64( quint32( src.shape ) ) << 32 ) | quint32( mi );
			if ( inGesture.contains( key ) )
				continue;	// both sides selected: both transform directly
			QModelIndex iShape = model->getBlockIndex( src.shape );
			Node * pn = scene->getNode( model, iShape );
			Shape * shape = shapeForBlock( src.shape );
			if ( !pn || !shape )
				continue;
			Vector3 local;
			if ( !tlGetVertexLocal( model, iShape, mi, local ) )
				continue;
			ElemVert ev;
			ev.shape = src.shape;
			ev.idx = mi;
			ev.origLocal = local;
			ev.origWorld = shapeRenderTrans( pn )
				* ( editDeformedCageActive() ? shape->skinVertex( mi, local ) : local );
			ev.currentLocal = local;
			ev.mirrorOf = i;
			elemVerts.append( ev );
			inGesture.insert( key );
		}
	}

	gizmoMode = mode;
	gizmoAxis = 0;
	gizmoPlane = 0;
	gizmoAxisLocal = false;
	gizmoTrackball = false;
	gizmoNum = QStringList() << QString() << QString() << QString();
	gizmoNumCur = 0;
	gizmoStartPos = mapFromGlobal( QCursor::pos() );
	gizmoBasisM = Matrix();	// element transforms use the global frame
	gizmoBasisOrig = gizmoBasisM;
	elemTransform = true;

	static const char * modeNames[4] = { "", "Move", "Rotate", "Scale" };
	emit gizmoStatus( tr( "%1 %2 element(s):  move mouse or type a value, X/Y/Z = axis, Ctrl = snap, LMB/Enter = commit, Esc = cancel" )
		.arg( QLatin1String( modeNames[mode] ) ).arg( elemVerts.size() ) );

	// Blender: the modal gesture owns the mouse and keyboard (see gizmoBegin)
	gizmoWrapOffset = QPoint();
	setMouseGrabEnabled( true );
	setKeyboardGrabEnabled( true );

	update();
	return true;
}

void GLView::gizmoUpdateElement( const QPoint & pos, Qt::KeyboardModifiers mods )
{
	if ( !elemTransform || !model )
		return;

	float dx = pos.x() - gizmoStartPos.x();
	float dy = pos.y() - gizmoStartPos.y();
	const bool numeric = gizmoNumActive();
	bool snap = ( ( ( mods & Qt::ControlModifier ) != 0 ) != snapDefaultOn ) && !numeric;
	if ( snap && !( snapAffect & ( 1 << ( gizmoMode - 1 ) ) ) )
		snap = false;
	snapIndicator = false;
	float precision = ( mods & Qt::ShiftModifier ) ? 0.2f : 1.0f;

	Matrix vm;
	vm.fromEuler( deg2rad( Rot[0] ), deg2rad( Rot[1] ), deg2rad( Rot[2] ) );
	Vector3 camRight( vm( 0, 0 ), vm( 0, 1 ), vm( 0, 2 ) );
	Vector3 camUp( vm( 1, 0 ), vm( 1, 1 ), vm( 1, 2 ) );
	Vector3 camFwd( vm( 2, 0 ), vm( 2, 1 ), vm( 2, 2 ) );

	// cache each shape's world transform to convert new world positions back to local
	QHash<int, Transform> xf;
	auto toLocal = [&]( int shape, const Vector3 & w ) {
		if ( !xf.contains( shape ) ) {
			Node * n = scene->getNode( model, model->getBlockIndex( shape ) );
			xf.insert( shape, n ? shapeRenderTrans( n ) : Transform() );
		}
		Transform wt = xf.value( shape );
		float sc = ( wt.scale != 0.0f ) ? wt.scale : 1.0f;
		return wt.rotation.inverted() * ( ( w - wt.translation ) * ( 1.0f / sc ) );
	};

	// Edit-mode dragging is a renderer preview.
	QSet<Shape *> previewShapes;
	auto previewVertex = [&]( ElemVert & ev, const Vector3 & cageLocal ) {
		Shape * shape = shapeForBlock( ev.shape );
		if ( shape && ev.idx >= 0 && ev.idx < shape->verts.size() ) {
			Vector3 rawLocal;
			if ( !editVertexRawLocal( shape, ev.idx, cageLocal, rawLocal ) )
				return;
			ev.currentLocal = rawLocal;
			shape->verts[ev.idx] = rawLocal;
			previewShapes.insert( shape );
		}
	};

	QString status;

	if ( gizmoMode == 1 ) {
		float wpp = std::max( (float)Dist, 0.01f ) * 2.0f / std::max( height(), 1 ) * precision;
		Vector3 deltaWorld;
		if ( numeric ) {
			if ( gizmoAxis == 0 )
				deltaWorld = Vector3( gizmoPartVal( gizmoNum, 0 ), gizmoPartVal( gizmoNum, 1 ), gizmoPartVal( gizmoNum, 2 ) );
			else {
				Vector3 u;
				u[gizmoAxis - 1] = 1.0f;
				deltaWorld = u * gizmoPartVal( gizmoNum, 0 );
			}
		} else if ( gizmoAxis == 0 ) {
			deltaWorld = camRight * ( dx * wpp ) + camUp * ( -dy * wpp );
		} else {
			Vector3 u;
			u[gizmoAxis - 1] = 1.0f;
			float amount = ( dx * wpp ) * ( Vector3::dotproduct( camRight, u ) >= 0 ? 1.0f : -1.0f )
			             + ( -dy * wpp ) * ( Vector3::dotproduct( camUp, u ) >= 0 ? 1.0f : -1.0f );
			deltaWorld = u * amount;
		}

		// element snapping (vertex/edge/face target): the selection median lands on the geometry under the
		// mouse.
		bool elemSnapped = false;
		if ( snap && snapTargetMode > 0 ) {
			Vector3 target;
			bool haveTarget = false;

			if ( snapTargetMode == 1 ) {
				// Blender vertex snap: nearest vertex to the cursor in SCREEN space.
				float bestD = 24.0f;
				for ( Shape * s : scene->shapes ) {
					if ( !s || s->isHidden() || s->verts.isEmpty() )
						continue;
					int sid = s->id();
					Transform wt = shapeRenderTrans( s );
					for ( int i = 0; i < s->verts.size(); i++ ) {
						bool dragged = false;
						for ( const auto & ev : elemVerts )
							if ( ev.shape == sid && ev.idx == i ) { dragged = true; break; }
						if ( dragged )
							continue;
						Vector3 wv = wt * editVertexLocal( s, i );
						QPointF sp;
						if ( !worldToScreen( wv, sp ) )
							continue;
						float d = float( std::hypot( sp.x() - pos.x(), sp.y() - pos.y() ) );
						if ( d < bestD ) {
							bestD = d;
							target = wv;
							haveTarget = true;
						}
					}
				}
			} else {
				// edge / face: surface raycast, then nearest point on the hit edge
				SceneRayHit sh = raycastScene( QPointF( pos ), -1 );
				if ( sh.shape ) {
					const Triangle & htri = sh.shape->triangles.at( sh.tri );
					int hitBlock = sh.shape->id();
					for ( const auto & ev : elemVerts ) {
						if ( ev.shape == hitBlock
							&& ( ev.idx == htri[0] || ev.idx == htri[1] || ev.idx == htri[2] ) ) {
							sh.shape = nullptr;
							break;
						}
					}
				}
				if ( sh.shape ) {
					Transform swt = shapeRenderTrans( sh.shape );
					target = swt * sh.hitLocal;
					const Triangle & tri = sh.shape->triangles.at( sh.tri );
					Vector3 va = editVertexLocal( sh.shape, tri[0] );
					Vector3 vb = editVertexLocal( sh.shape, tri[1] );
					Vector3 vc = editVertexLocal( sh.shape, tri[2] );
					if ( snapTargetMode == 2 ) {
						auto closest = [&sh]( const Vector3 & a, const Vector3 & b ) {
							Vector3 d = b - a;
							float len2 = d.squaredLength();
							float t = ( len2 > 1.0e-12f )
							          ? std::min( std::max( Vector3::dotproduct( sh.hitLocal - a, d ) / len2, 0.0f ), 1.0f ) : 0.0f;
							return a + d * t;
						};
						Vector3 p01 = closest( va, vb ), p12 = closest( vb, vc ), p20 = closest( vc, va );
						float d01 = ( p01 - sh.hitLocal ).squaredLength();
						float d12 = ( p12 - sh.hitLocal ).squaredLength();
						float d20 = ( p20 - sh.hitLocal ).squaredLength();
						target = swt * ( d01 <= d12 && d01 <= d20 ? p01 : ( d12 <= d20 ? p12 : p20 ) );
					}
					haveTarget = true;
				}
			}

			if ( haveTarget ) {
				// Snap Base over the dragged vertices' original positions
				Vector3 base = elemPivot;	// median (the element pivot)
				if ( !elemVerts.isEmpty() ) {
					if ( snapBase == 0 ) {
						float bd = 1.0e30f;
						for ( const auto & ev : elemVerts ) {
							float d = ( ev.origWorld - target ).squaredLength();
							if ( d < bd ) {
								bd = d;
								base = ev.origWorld;
							}
						}
					} else if ( snapBase == 1 ) {
						Vector3 mn = elemVerts.first().origWorld, mx = mn;
						for ( const auto & ev : elemVerts ) {
							for ( int c = 0; c < 3; c++ ) {
								mn[c] = std::min( mn[c], ev.origWorld[c] );
								mx[c] = std::max( mx[c], ev.origWorld[c] );
							}
						}
						base = ( mn + mx ) / 2.0f;
					} else if ( snapBase == 3 && !pickedElems.isEmpty() ) {
						base = pickedElems.constLast().worldPos;	// active element
					}
				}

				deltaWorld = target - base;
				// constrain the snap to the locked axis: move only along it so the
				// vertex's axis coordinate matches the target vertex (Blender G,X +
				// vertex snap), instead of jumping the whole way onto the target
				if ( gizmoAxis > 0 ) {
					float a = deltaWorld[gizmoAxis - 1];
					deltaWorld = Vector3();
					deltaWorld[gizmoAxis - 1] = a;
				}
				elemSnapped = true;
				snapIndicator = true;
				snapIndicatorPos = target;	// Blender: the marker sits on the snap target
			}
		}

		// grid stepping ONLY when the Grid Step target is selected. With a
		// vertex/edge/face target, an un-hit move is free (Blender), not grid-
		// snapped - otherwise snapping to nothing quietly jumps to the grid.
		if ( snap && snapTargetMode == 0 && !elemSnapped && gizmoSnapStep > 0 ) {
			for ( int c = 0; c < 3; c++ )
				deltaWorld[c] = std::round( deltaWorld[c] / gizmoSnapStep ) * gizmoSnapStep;
		}
		gizmoLastParam = deltaWorld;
		for ( auto & ev : elemVerts ) {
			if ( ev.mirrorOf >= 0 )
				continue;	// X-mirror follower: set from its source below
			// proportional followers move by delta scaled by their falloff
			previewVertex( ev, toLocal( ev.shape, ev.origWorld + deltaWorld * ev.falloff ) );
		}
		status = tr( "Move: %1, %2, %3" ).arg( deltaWorld[0], 0, 'f', 3 ).arg( deltaWorld[1], 0, 'f', 3 ).arg( deltaWorld[2], 0, 'f', 3 );
	} else if ( gizmoMode == 2 ) {
		float angle = numeric ? gizmoPartVal( gizmoNum, 0 ) : dx * 0.5f * precision;
		if ( snap && gizmoRotSnapDeg > 0.0f )
			angle = std::round( angle / gizmoRotSnapDeg ) * gizmoRotSnapDeg;
		Vector3 axis;
		if ( gizmoAxis == 0 )
			axis = camFwd;
		else
			axis[gizmoAxis - 1] = 1.0f;
		Quat q;
		q.fromAxisAngle( axis, deg2rad( angle ) );
		Matrix dr;
		dr.fromQuat( q );
		gizmoLastParam = Vector3( angle, 0.0f, 0.0f );
		for ( auto & ev : elemVerts ) {
			if ( ev.mirrorOf >= 0 )
				continue;	// X-mirror follower
			Matrix drf = dr;
			if ( ev.falloff < 0.999f ) {   // proportional: rotate by angle*falloff
				Quat qf; qf.fromAxisAngle( axis, deg2rad( angle * ev.falloff ) );
				drf.fromQuat( qf );
			}
			Vector3 w = elemPivot + drf * ( ev.origWorld - elemPivot );
			previewVertex( ev, toLocal( ev.shape, w ) );
		}
		status = tr( "Rotate: %1°" ).arg( angle, 0, 'f', 1 );
	} else if ( gizmoMode == 3 ) {
		float factor = numeric ? gizmoPartVal( gizmoNum, 0 ) : 1.0f + dx * 0.01f * precision;
		if ( snap )
			factor = std::round( factor * 10.0f ) / 10.0f;
		gizmoLastParam = Vector3( factor, 0.0f, 0.0f );
		for ( auto & ev : elemVerts ) {
			if ( ev.mirrorOf >= 0 )
				continue;	// X-mirror follower
			// proportional followers scale toward 1 by their falloff
			const float ff = ( ev.falloff < 0.999f ) ? ( 1.0f + ( factor - 1.0f ) * ev.falloff ) : factor;
			Vector3 rel = ev.origWorld - elemPivot; if ( gizmoAxis > 0 ) rel[gizmoAxis - 1] *= ff; else rel = rel * ff; Vector3 w = elemPivot + rel;	/* axis-constrained scale (Blender S,X/Y/Z) */
			previewVertex( ev, toLocal( ev.shape, w ) );
		}
		status = tr( "Scale: ×%1" ).arg( factor, 0, 'f', 3 );
	}
	// X-mirror followers take their source's new position with local X
	// negated (raw/authored space, so deformed cages mirror sanely)
	for ( auto & ev : elemVerts ) {
		if ( ev.mirrorOf < 0 || ev.mirrorOf >= elemVerts.size() )
			continue;
		const Vector3 & srcL = elemVerts.at( ev.mirrorOf ).currentLocal;
		Vector3 mLocal = srcL;
		mLocal[qBound( 0, mirrorAxis, 2 )] = -mLocal[qBound( 0, mirrorAxis, 2 )];
		Shape * shape = shapeForBlock( ev.shape );
		if ( shape && ev.idx >= 0 && ev.idx < shape->verts.size() ) {
			ev.currentLocal = mLocal;
			shape->verts[ev.idx] = mLocal;
			previewShapes.insert( shape );
		}
	}
	for ( Shape * shape : previewShapes )
		shape->clearHash();

	static const char * axisNames[4] = { "view", "X", "Y", "Z" };
	emit gizmoStatus( status + tr( "   [axis: %1]" ).arg( QLatin1String( axisNames[gizmoAxis] ) ) );
	update();
}

// value-column index of a vertex position field (BSTriShape or legacy)
static QModelIndex tlVertexValueIndex( NifModel * model, const QModelIndex & iShape, int vi,
	TlVertexFieldCache & cache )
{
	const int blockNum = model->getBlockNumber( iShape );
	if ( cache.shapeBlock != blockNum ) {
		cache.shapeBlock = blockNum;
		cache.fieldRow = -1;
		cache.iVerts = QModelIndex();
		cache.iVData = model->getIndex( iShape, "Vertex Data" );
		if ( cache.iVData.isValid() && model->rowCount( cache.iVData ) > 0 ) {
			// resolve through the name path once so field conditions apply
			QModelIndex f = model->getIndex( model->getIndex( cache.iVData, 0 ), "Vertex" );
			cache.fieldRow = f.isValid() ? f.row() : -1;
		}
		if ( cache.fieldRow < 0 ) {
			cache.iVerts = model->getIndex( model->getBlockIndex( model->getLink( iShape, "Data" ) ), "Vertices" );
			if ( !cache.iVerts.isValid() )
				cache.iVerts = model->getIndex( iShape, "Vertices" );
		}
	}
	QModelIndex iv;
	if ( cache.fieldRow >= 0 && vi >= 0 && vi < model->rowCount( cache.iVData ) )
		iv = model->index( cache.fieldRow, 0, model->index( vi, 0, cache.iVData ) );
	else if ( cache.iVerts.isValid() && vi >= 0 && vi < model->rowCount( cache.iVerts ) )
		iv = model->index( vi, 0, cache.iVerts );
	if ( iv.isValid() )
		return iv.sibling( iv.row(), NifModel::ValueCol );
	return QModelIndex();
}

static QModelIndex tlVertexValueIndex( NifModel * model, const QModelIndex & iShape, int vi )
{
	TlVertexFieldCache cache;
	return tlVertexValueIndex( model, iShape, vi, cache );
}

//! Area-weighted normal accumulation for a subset of verts (current model
//! positions); shared by the direct write (tlRecalcNormalsSubset) and the
//! undo-tracked write (tlPushNormalCommands).
static QHash<int, Vector3> tlAccumulateAreaNormals( NifModel * model, const QModelIndex & iShape,
	const QSet<int> & verts )
{
	QHash<int, Vector3> acc;
	QModelIndex iVD = model->getIndex( iShape, "Vertex Data" );
	QModelIndex iTris = model->getIndex( iShape, "Triangles" );
	if ( !iVD.isValid() || !iTris.isValid() || verts.isEmpty() )
		return acc;
	// non-reporting probe: a layout without normals is normal, not a warning
	if ( !model->getItem( model->getIndex( iVD, 0 ), "Normal" ) )
		return acc;
	const int numVerts = model->get<int>( iShape, "Num Vertices" );
	const int numTris = model->get<int>( iShape, "Num Triangles" );
	QVector<Vector3> pos( numVerts );
	for ( int i = 0; i < numVerts; i++ )
		pos[i] = model->get<Vector3>( model->getIndex( iVD, i ), "Vertex" );
	for ( int v : verts )
		if ( v >= 0 && v < numVerts )
			acc.insert( v, Vector3() );
	for ( int t = 0; t < numTris; t++ ) {
		Triangle tri = model->get<Triangle>( model->getIndex( iTris, t ) );
		if ( !( acc.contains( tri[0] ) || acc.contains( tri[1] ) || acc.contains( tri[2] ) ) )
			continue;
		// unnormalized cross = area weighting (degenerate scaffolds contribute 0)
		Vector3 n = Vector3::crossproduct( pos.at( tri[1] ) - pos.at( tri[0] ),
			pos.at( tri[2] ) - pos.at( tri[0] ) );
		for ( int c = 0; c < 3; c++ ) {
			auto it = acc.find( tri[c] );
			if ( it != acc.end() )
				it.value() += n;
		}
	}
	return acc;
}

//! Recompute the given verts' normals via ChangeValueCommands, so the writes
//! join the currently open transaction (the extrude-chained move commit) and
//! undo with it — no whole-model snapshot, no reload.
static void tlPushNormalCommands( NifModel * model, const QModelIndex & iShape, const QSet<int> & verts )
{
	if ( !model || !model->undoStack )
		return;
	TlCommandBatch batch( model );
	batch.touch( model->getBlockNumber( iShape ) );
	const QHash<int, Vector3> acc = tlAccumulateAreaNormals( model, iShape, verts );
	QModelIndex iVD = model->getIndex( iShape, "Vertex Data" );
	// resolve the "Normal" field's row once (rows are structurally identical);
	// direct child indexing below still tolerates incomplete rows (null item)
	int normalFieldRow = -1;
	for ( auto it = acc.constBegin(); it != acc.constEnd(); ++it ) {
		Vector3 n = it.value();
		if ( n.squaredLength() < 1.0e-16f )
			continue;
		n.normalize();
		QModelIndex row = model->getIndex( iVD, it.key() );
		if ( normalFieldRow < 0 ) {
			const NifItem * nItem = model->getItem( row, "Normal" );
			if ( !nItem )
				continue;	// tolerate an incomplete row rather than warn per vertex
			normalFieldRow = nItem->row();
		}
		// ValueCol, not column 0.
		QModelIndex nIdx = model->index( normalFieldRow, NifModel::ValueCol, row );
		const NifItem * item = nIdx.isValid() ? static_cast<const NifItem *>( nIdx.internalPointer() ) : nullptr;
		if ( !item )
			continue;
		NifValue oldVal = item->value();
		NifValue newVal = oldVal;
		newVal.set<ByteVector3>( n, model, item );
		if ( !( oldVal == newVal ) )
			model->undoStack->push( new ChangeValueCommand( nIdx, oldVal, newVal, GLView::tr( "Normal" ), model ) );
	}
}

void GLView::gizmoEndElement( bool commit )
{
	if ( !elemTransform )
		return;
	int mode = gizmoMode;		// captured before clearing, for the redo panel
	int axis = gizmoAxis;
	elemTransform = false;
	gizmoMode = 0;
	setMouseGrabEnabled( false );	// the gesture owned the mouse + keyboard
	setKeyboardGrabEnabled( false );
	emit gizmoStatus( QString() );

	if ( model ) {
		if ( commit ) {
			// Undo via per-vertex value commands rather than a whole-model snapshot: serialising the entire
			// FO4 model on every edit is slow and was corrupting some files.
			ChangeValueCommand::createTransaction();
			{
				TlCommandBatch batch( model );
				TlVertexFieldCache fieldCache;
				for ( const ElemVert & ev : elemVerts ) {
					QModelIndex iShape = model->getBlockIndex( ev.shape );
					QModelIndex vIdx = tlVertexValueIndex( model, iShape, ev.idx, fieldCache );
					const NifItem * item = vIdx.isValid() ? static_cast<const NifItem *>( vIdx.internalPointer() ) : nullptr;
					if ( !item )
						continue;
					NifValue oldVal = item->value();
					NifValue newVal = oldVal;
					bool half = item->hasValueType( NifValue::tHalfVector3 );
					if ( half )
						newVal.set<HalfVector3>( HalfVector3( ev.currentLocal ), model, item );
					else
						newVal.set<Vector3>( ev.currentLocal, model, item );
					if ( !( oldVal == newVal ) ) {
						model->undoStack->push( new ChangeValueCommand( vIdx, oldVal, newVal, tr( "Vertex" ), model ) );
						batch.touch( ev.shape );
					}
				}
			}
			// freeze the gesture for the edit-mode operator redo panel
			lastGestureElement = true;
			lastElemMode = mode;
			lastElemAxis = axis;
			lastElemVerts = elemVerts;
			lastElemPivot = elemPivot;
			lastUndoIndex = model->undoStack ? model->undoStack->index() : -1;
			if ( extrudeChainArmed ) {
				// the move belongs to an extrude: refresh the new walls' and
				// cap's normals for the final positions inside this same
				// transaction, then arm the extrude redo panel instead of the
				// plain transform panel
				extrudeChainArmed = false;
				if ( extrudeTouchedShape >= 0 && !extrudeTouchedVerts.isEmpty() )
					tlPushNormalCommands( model, model->getBlockIndex( extrudeTouchedShape ),
						extrudeTouchedVerts );
				armExtrudeRedoPanel( ( mode == 1 ) ? gizmoLastParam : Vector3() );
			} else {
				emit transformGesture( mode, axis, gizmoLastParam );
			}
		} else {
			// cancel: the model was never touched; restore only the renderer preview
			QSet<Shape *> restored;
			for ( const ElemVert & ev : elemVerts ) {
				Shape * shape = shapeForBlock( ev.shape );
				if ( shape && ev.idx >= 0 && ev.idx < shape->verts.size() ) {
					shape->verts[ev.idx] = ev.origLocal;
					restored.insert( shape );
				}
			}
			for ( Shape * shape : restored ) shape->clearHash();
			if ( extrudeChainArmed ) {
				// Esc after E: the extrusion stays in place at zero offset
				// (Blender); the panel still lets the offset be dialed in
				extrudeChainArmed = false;
				armExtrudeRedoPanel( Vector3() );
			}
		}
	}

	elemVerts.clear();
	refreshPickedElementPositions();
	update();
}

//! Blender-style popup placement: move a modal dialog so `onCursor` (usually its primary action button) opens
//! directly under the pointer for an instant click.
void tlStyleConfirmPopup( QMessageBox * box, QPushButton * preferred )
{
	if ( !box )
		return;
	box->setWindowFlags( ( box->windowFlags() | Qt::FramelessWindowHint )
		& ~Qt::WindowTitleHint & ~Qt::WindowSystemMenuHint );
	box->setIcon( QMessageBox::NoIcon );
	// no title text either: the frame is gone, but QMessageBox still reserves
	// width for a caption nobody can see, which is half of why it was so wide
	box->setWindowTitle( QString() );
	// AND THE LAYOUT'S OWN MARGINS, which the stylesheet cannot reach.
	if ( QLayout * lay = box->layout() ) {
		lay->setContentsMargins( 6, 5, 6, 5 );
		lay->setSpacing( 4 );
		// SHRINK TO WHAT IS IN IT.
		lay->setSizeConstraint( QLayout::SetFixedSize );
	}
	// AND THE BUTTON ROW'S MARGINS, which are a second set inside the first.
	if ( QDialogButtonBox * bb = box->findChild<QDialogButtonBox *>() ) {
		bb->setCenterButtons( true );
		if ( QLayout * blay = bb->layout() ) {
			blay->setContentsMargins( 0, 0, 0, 0 );
			blay->setSpacing( 4 );
		}
	}
	box->setStyleSheet( QStringLiteral(
		"QMessageBox { background: %1; border: 1px solid %2; }"
		"QLabel { color: %3; padding: 1px 2px 3px 2px; }"
		"QPushButton { background: %4; color: %3; border: 1px solid %2;"
		"  border-radius: 3px; padding: 1px 8px; min-width: 68px; }"
		"QPushButton:hover { background: %5; }"
		"QPushButton:pressed { background: %6; }" )
		.arg( wwSkinColor( "bgCard" ), wwSkinColor( "border" ), wwSkinColor( "text" ),
			wwSkinColor( "bgBtn" ), wwSkinColor( "bgBtnHover" ), wwSkinColor( "bgBtnDown" ) ) );
	// THE DEFAULT BUTTON IS THE SELECTION BLUE WITH WHITE ON IT:
	// `accent` is this skin's orange — the Collision tabs and the skull glyph use it — so accenting the
	// default answer painted Delete orange, which reads as a warning rather than "this is what Enter does".
	if ( preferred ) {
		preferred->setStyleSheet( QStringLiteral(
			"QPushButton { background: %1; color: %2; border: 1px solid %1;"
			"  border-radius: 3px; padding: 1px 8px; min-width: 68px; }"
			"QPushButton:hover { border: 1px solid %2; }" )
			.arg( wwSkinColor( "selBgActive" ), wwSkinColor( "textBright" ) ) );
		preferred->setDefault( true );
	}
}

static void tlPlacePopupAtCursor( QWidget * box, QWidget * onCursor )
{
	if ( !box )
		return;
	// show() realizes and lays the dialog out (so the button's real screen position exists) but does not paint
	// until the event loop starts inside exec() — so repositioning now is flicker-free.
	box->adjustSize();
	box->show();
	// the pointer as it was when the popup opened, not wherever it drifts to
	// while the placement is being redone below
	const QPoint cursor = QCursor::pos();

	auto place = [box, onCursor, cursor]() {
		const QPoint anchor = ( onCursor && box->isAncestorOf( onCursor ) )
			? onCursor->mapToGlobal( onCursor->rect().center() )
			: box->frameGeometry().center();
		// shift the whole window so the anchor lands on the cursor (delta is
		// coordinate-system agnostic, sidestepping frame-margin confusion)
		box->move( box->pos() + ( cursor - anchor ) );
		// clamp back onto the cursor's screen if an edge pushed it off
		if ( QScreen * scr = QGuiApplication::screenAt( cursor ) ) {
			const QRect avail = scr->availableGeometry();
			const QRect fg = box->frameGeometry();
			QPoint adj;
			if ( fg.left() < avail.left() ) adj.setX( avail.left() - fg.left() );
			else if ( fg.right() > avail.right() ) adj.setX( avail.right() - fg.right() );
			if ( fg.top() < avail.top() ) adj.setY( avail.top() - fg.top() );
			else if ( fg.bottom() > avail.bottom() ) adj.setY( avail.bottom() - fg.bottom() );
			if ( !adj.isNull() )
				box->move( box->pos() + adj );
		}
	};

	place();
	// AND AGAIN, ONCE THE EVENT LOOP HAS SEEN IT:
	// show() is not the end of the layout.
	QTimer::singleShot( 0, box, place );
}

void GLView::showDeleteMenu()
{
	if ( !editMode || pickedElems.isEmpty() ) {
		emit gizmoStatus( tr( "Delete needs a selection in edit mode" ) );
		return;
	}
	AutoCloseMenu m;
	m.addSection( tr( "Delete" ) );
	QAction * aVerts = m.addAction( tr( "Vertices" ) );
	QAction * aEdges = m.addAction( tr( "Edges" ) );
	QAction * aFaces = m.addAction( tr( "Faces" ) );
	m.addSeparator();
	QAction * aOnlyFaces = m.addAction( tr( "Only Faces" ) );
	QAction * r = m.exec( QCursor::pos() );
	if ( r == aVerts )
		deleteGeometry( 0 );
	else if ( r == aEdges )
		deleteGeometry( 1 );
	else if ( r == aFaces )
		deleteGeometry( 2 );
	else if ( r == aOnlyFaces )
		deleteGeometry( 3 );
}

/*
 *  Separate / Join / Duplicate (Blender P / Ctrl+J / Shift+D)
 */

//! Clone a block verbatim (all fields, incl. packed vertex data so normals are
//! preserved byte-for-byte) and append it; returns the new block's index.
static QModelIndex tlCloneBlock( NifModel * nif, const QModelIndex & iBlock )
{
	if ( !iBlock.isValid() )
		return QModelIndex();
	QByteArray data;
	QBuffer buffer( &data );
	if ( buffer.open( QIODevice::WriteOnly ) && nif->saveIndex( buffer, iBlock ) ) {
		buffer.close();
		if ( buffer.open( QIODevice::ReadOnly ) ) {
			QModelIndex nb = nif->insertNiBlock( nif->itemName( iBlock ), nif->getBlockCount() );
			// loadIndex populates every item without setting Loading state (the full-file loader does), so on
			// a high-poly block each of tens of thousands of value/array writes emits a change signal and the
			// live scene reacts per write — quadratic, a multi-second freeze.
			nif->setState( BaseModel::Loading );
			nif->loadIndex( buffer, nb );
			nif->restoreState();
			nif->dataChanged( nb, nb );
			return nb;
		}
	}
	return QModelIndex();
}

//! Keep only the triangles of a BSTriShape for which keep(triIndex) is true;
//! rewrites Num Triangles / Triangles / Data Size (verts are left in place).
static int tlKeepTriangles( NifModel * nif, const QModelIndex & iShape, const std::function<bool( int )> & keep )
{
	QModelIndex iTris = nif->getIndex( iShape, "Triangles" );
	if ( !iTris.isValid() || !nif->getIndex( iShape, "Num Triangles" ).isValid() )
		return 0;
	int numTris = nif->get<int>( iShape, "Num Triangles" );
	int numVerts = nif->get<int>( iShape, "Num Vertices" );
	int dataSize = nif->get<int>( iShape, "Data Size" );
	int stride = ( numVerts > 0 ) ? ( dataSize - numTris * 6 ) / numVerts : 0;
	QVector<Triangle> kept;
	for ( int t = 0; t < numTris && t < nif->rowCount( iTris ); t++ ) {
		Triangle tri = nif->get<Triangle>( nif->getIndex( iTris, t ) );
		if ( keep( t ) )
			kept.append( tri );
	}
	// suppress the per-write dataChanged storm: a large kept-triangle rewrite
	// otherwise makes every live view (edit overlay, block list) react per
	// write, which is quadratic and freezes on high-poly shapes
	nif->setState( BaseModel::Processing );
	nif->set<int>( iShape, "Num Triangles", kept.size() );
	nif->updateArraySize( iTris );
	for ( int t = 0; t < kept.size(); t++ )
		nif->set<Triangle>( nif->getIndex( iTris, t ), kept[t] );
	if ( stride > 0 )
		nif->set<int>( iShape, "Data Size", numVerts * stride + kept.size() * 6 );
	nif->restoreState();
	nif->dataChanged( iShape, iShape );
	return kept.size();
}

//! Clone the block plus its shader / alpha property so a split-off mesh does
//! not share a property block with the original; returns the new block number.
static int tlCloneShapeWithProps( NifModel * nif, int srcBlock )
{
	QModelIndex iNew = tlCloneBlock( nif, nif->getBlockIndex( srcBlock ) );
	if ( !iNew.isValid() )
		return -1;
	int nNew = nif->getBlockNumber( iNew );
	for ( const char * prop : { "Shader Property", "Alpha Property" } ) {
		int ref = nif->getLink( nif->getBlockIndex( srcBlock ), prop );
		if ( ref < 0 )
			continue;
		QModelIndex ic = tlCloneBlock( nif, nif->getBlockIndex( ref ) );
		if ( ic.isValid() )
			nif->setLink( nif->getBlockIndex( nNew ), prop, nif->getBlockNumber( ic ) );
	}
	return nNew;
}

//! Blender-style unique name: strip any trailing ".NNN" to a stem, then return
//! stem.001 / .002 ... using the lowest number not already a node name.
static QString tlUniqueNodeName( NifModel * nif, const QString & name )
{
	QString stem = name;
	int dot = name.lastIndexOf( QLatin1Char( '.' ) );
	if ( dot > 0 && name.size() - dot - 1 >= 3 ) {
		bool allDigits = true;
		for ( int i = dot + 1; i < name.size(); i++ ) {
			if ( !name.at( i ).isDigit() ) {
				allDigits = false;
				break;
			}
		}
		if ( allDigits )
			stem = name.left( dot );
	}

	QSet<QString> used;
	for ( int b = 0; b < nif->getBlockCount(); b++ ) {
		QModelIndex ib = nif->getBlockIndex( b );
		if ( nif->getIndex( ib, "Name" ).isValid() )
			used.insert( nif->get<QString>( ib, "Name" ) );
	}
	for ( int n = 1; n < 100000; n++ ) {
		QString cand = stem + QString::asprintf( ".%03d", n );
		if ( !used.contains( cand ) )
			return cand;
	}
	return stem + QStringLiteral( ".001" );
}

void GLView::showSeparateMenu()
{
	if ( !editMode || pickedElems.isEmpty() ) {
		emit gizmoStatus( tr( "Separate needs a selection in edit mode" ) );
		return;
	}
	AutoCloseMenu m;
	m.setToolTipsVisible( true );
	m.addSection( tr( "Separate" ) );
	QAction * aSel = m.addAction( tr( "Selection" ) );
	// The count is in the item text because these two act on the WHOLE mesh, not on the selection: "By Loose
	// Parts" on a seam-heavy mesh can make a lot of objects and the honest place to say so is before the
	// click, not in the status bar after it.
	const int nLoose = separateGroupsPreview( true );
	const int nSeg = separateGroupsPreview( false );
	QAction * aLoose = m.addAction( nLoose > 0
		? tr( "By Loose Parts (+%1)" ).arg( nLoose ) : tr( "By Loose Parts" ) );
	QAction * aSeg = m.addAction( nSeg > 0
		? tr( "By Segment (+%1)" ).arg( nSeg ) : tr( "By Segment" ) );
	aLoose->setEnabled( nLoose > 0 );
	aSeg->setEnabled( nSeg > 0 );
	aLoose->setToolTip( nLoose > 0
		? tr( "Split every edited mesh into its connected pieces, making %1 new object(s)" ).arg( nLoose )
		: tr( "Every edited mesh is already a single connected piece" ) );
	aSeg->setToolTip( nSeg > 0
		? tr( "One new object per Fallout 4 sub-index segment, making %1 new object(s)" ).arg( nSeg )
		: tr( "Blender separates by material slot; a NIF shape has exactly one shader "
			"property and its segments carry no material, so segments are the only "
			"per-face grouping a NIF has — and this mesh has none" ) );
	QAction * r = m.exec( QCursor::pos() );
	if ( r == aSel )
		separateSelection();
	else if ( r == aLoose )
		separateByGroups( true );
	else if ( r == aSeg )
		separateByGroups( false );
}

//! Recursively snapshot every leaf value of an item subtree (order matches
//! tlRestoreValues' traversal). Generic — captures any field layout exactly.
static void tlCaptureValues( NifModel * nif, const QModelIndex & idx, QVector<NifValue> & out )
{
	const int rc = nif->rowCount( idx );
	if ( rc > 0 ) {
		for ( int r = 0; r < rc; r++ )
			tlCaptureValues( nif, nif->getIndex( idx, r ), out );
	} else {
		out.append( nif->getValue( idx ) );
	}
}

static void tlRestoreValues( NifModel * nif, const QModelIndex & idx, const QVector<NifValue> & in, int & pos )
{
	const int rc = nif->rowCount( idx );
	if ( rc > 0 ) {
		for ( int r = 0; r < rc; r++ )
			tlRestoreValues( nif, nif->getIndex( idx, r ), in, pos );
	} else if ( pos < in.size() ) {
		nif->setIndexValue( idx, in.at( pos++ ) );
	}
}

//! Follow a triangle-count change through a BSSubIndexTriShape's segment ranges. Defined further down (it needs
//! blockInherits on the shape); declared here so the undo commands can call it from redo().
static void tlSyncSegments( NifModel * m, const QModelIndex & iShape, int oldNT );

//! Snapshot/restore of a BSSubIndexTriShape's Segment subtree + Num Primitives.
struct TlSegmentSnapshot
{
	void capture( NifModel * nif, const QModelIndex & iShape )
	{
		QModelIndex iSeg = nif->getIndex( iShape, "Segment" );
		if ( iSeg.isValid() ) {
			has = true;
			tlCaptureValues( nif, iSeg, state );
		}
		if ( nif->getIndex( iShape, "Num Primitives" ).isValid() )
			numPrim = nif->get<quint32>( iShape, "Num Primitives" );
	}

	//! caller is already inside setState( Processing )
	void restore( NifModel * nif, const QModelIndex & iShape ) const
	{
		if ( !has )
			return;
		QModelIndex iSeg = nif->getIndex( iShape, "Segment" );
		if ( iSeg.isValid() ) {
			int pos = 0;
			tlRestoreValues( nif, iSeg, state, pos );
		}
		if ( nif->getIndex( iShape, "Num Primitives" ).isValid() )
			nif->set<quint32>( iShape, "Num Primitives", numPrim );
	}

	bool has = false;
	quint32 numPrim = 0;
	QVector<NifValue> state;
};

//! In-place undo for arbitrary single-shape topology rewrites (Loop Cut, Subdivide, Dissolve, Symmetrize —
//! anything that rewrites triangles or removes verts): the constructor snapshots the shape's counts + the whole
//! Vertex Data and Triangles subtrees as typed values; undo restores them exactly.
class TlShapeStateCommand final : public QUndoCommand
{
public:
	TlShapeStateCommand( NifModel * model, const QModelIndex & iShape,
		const QString & text, std::function<void()> applyFn )
		: nif( model ), block( iShape ), apply( std::move( applyFn ) )
	{
		setText( text );
		oldNV = nif->get<int>( iShape, "Num Vertices" );
		oldNT = nif->get<int>( iShape, "Num Triangles" );
		oldDataSize = nif->get<int>( iShape, "Data Size" );
		QModelIndex iBound = nif->getIndex( iShape, "Bounding Sphere" );
		if ( iBound.isValid() ) {
			boundCenter = nif->get<Vector3>( iBound, "Center" );
			boundRadius = nif->get<float>( iBound, "Radius" );
		}
		tlCaptureValues( nif, nif->getIndex( iShape, "Vertex Data" ), vertexState );
		tlCaptureValues( nif, nif->getIndex( iShape, "Triangles" ), triState );
		// FO4 sub-index segments: a triangle rewrite (e.g. Separate) also rewrites each slot's Start Index /
		// Num Primitives, so snapshot the Segment subtree to restore it.
		QModelIndex iSeg = nif->getIndex( iShape, "Segment" );
		if ( iSeg.isValid() ) {
			hasSeg = true;
			tlCaptureValues( nif, iSeg, segState );
		}
		if ( nif->getIndex( iShape, "Num Primitives" ).isValid() )
			oldNumPrim = nif->get<quint32>( iShape, "Num Primitives" );
	}

	void redo() override
	{
		if ( QModelIndex( block ).isValid() && apply ) {
			apply();
			// The op just changed Num Triangles and the FO4 segment table indexes that array by position, so
			// the ranges have to follow.
			if ( !segExact )
				tlSyncSegments( nif, QModelIndex( block ), oldNT );
		}
	}

	//! The op rebuilt the segment ranges itself, exactly (from a keep mask).
	//! Set right after construction; redo() then leaves the table alone.
	bool segExact = false;

	void undo() override
	{
		QModelIndex iShape( block );
		if ( !iShape.isValid() )
			return;
		nif->setState( BaseModel::Processing );
		QModelIndex iVD = nif->getIndex( iShape, "Vertex Data" );
		QModelIndex iTris = nif->getIndex( iShape, "Triangles" );
		nif->set<int>( iShape, "Num Vertices", oldNV );
		nif->updateArraySize( iVD );
		// Growing Vertex Data back (undo of a vert-removing op like Separate's compaction or Dissolve) leaves
		// each restored row's #ARG#-conditional skin arrays 0-length until a deferred cascade — which would
		// misalign the positional restore below.
		for ( int v = 0; v < oldNV; v++ ) {
			QModelIndex row = nif->getIndex( iVD, v );
			for ( const char * fld : { "Bone Weights", "Bone Indices" } ) {
				QModelIndex a = nif->getIndex( row, fld );
				if ( a.isValid() )
					nif->updateArraySize( a );
			}
		}
		nif->set<int>( iShape, "Num Triangles", oldNT );
		nif->updateArraySize( iTris );
		int pos = 0;
		tlRestoreValues( nif, iVD, vertexState, pos );
		pos = 0;
		tlRestoreValues( nif, iTris, triState, pos );
		nif->set<int>( iShape, "Data Size", oldDataSize );
		QModelIndex iBound = nif->getIndex( iShape, "Bounding Sphere" );
		if ( iBound.isValid() ) {
			nif->set<Vector3>( iBound, "Center", boundCenter );
			nif->set<float>( iBound, "Radius", boundRadius );
		}
		if ( hasSeg ) {
			QModelIndex iSeg = nif->getIndex( iShape, "Segment" );
			if ( iSeg.isValid() ) {
				int spos = 0;
				tlRestoreValues( nif, iSeg, segState, spos );
			}
			if ( nif->getIndex( iShape, "Num Primitives" ).isValid() )
				nif->set<quint32>( iShape, "Num Primitives", oldNumPrim );
		}
		nif->restoreState();
		nif->dataChanged( iShape, iShape );
	}

private:
	NifModel * nif;
	QPersistentModelIndex block;
	std::function<void()> apply;
	int oldNV = 0, oldNT = 0, oldDataSize = 0;
	Vector3 boundCenter;
	float boundRadius = 0.0f;
	QVector<NifValue> vertexState, triState;
	bool hasSeg = false;
	quint32 oldNumPrim = 0;
	QVector<NifValue> segState;
};

//! Remove ONE null (-1) entry from a node's Children array, scanning from the end — removeNiBlock turns our
//! appended child link into a null ref, and addLink would append another slot on redo instead of reusing it.
static bool tlRemoveNullChildLink( NifModel * nif, int parentBlock )
{
	QModelIndex iParent = nif->getBlockIndex( parentBlock );
	QModelIndex iSize = nif->getIndex( iParent, "Num Children" );
	QModelIndex iArray = nif->getIndex( iParent, "Children" );
	if ( !iSize.isValid() || !iArray.isValid() )
		return false;
	const int n = nif->get<int>( iSize );
	for ( int c = n - 1; c >= 0; c-- ) {
		if ( nif->getLink( nif->getIndex( iArray, c ) ) != -1 )
			continue;
		for ( int j = c; j < n - 1; j++ )
			nif->setLink( nif->getIndex( iArray, j ),
				nif->getLink( nif->getIndex( iArray, j + 1 ) ) );
		nif->set<int>( iSize, n - 1 );
		nif->updateArraySize( iArray );
		return true;
	}
	return false;
}

//! In-place undo for operators that only APPEND new blocks (object-mode Duplicate, Separate's clone, Add
//! Primitive): redo runs the creation closure and records the appended block range; undo removes those blocks
//! (highest first) and prunes the null child links the removal leaves in the recorded parents.
class TlBlockAppendCommand final : public QUndoCommand
{
public:
	TlBlockAppendCommand( NifModel * model, const QString & text,
		std::function<void()> createFn,
		std::shared_ptr<QVector<int>> linkedParentsOut = nullptr )
		: nif( model ), create( std::move( createFn ) ),
		linkedParents( std::move( linkedParentsOut ) )
	{
		setText( text );
	}
	void redo() override
	{
		base = nif->getBlockCount();
		if ( linkedParents )
			linkedParents->clear();
		if ( create )
			create();
		made = nif->getBlockCount() - base;
	}
	void undo() override
	{
		for ( int b = base + made - 1; b >= base; b-- )
			if ( b < nif->getBlockCount() )
				nif->removeNiBlock( b );
		if ( linkedParents )
			for ( int p : std::as_const( *linkedParents ) )
				tlRemoveNullChildLink( nif, p );
	}
private:
	NifModel * nif;
	std::function<void()> create;
	std::shared_ptr<QVector<int>> linkedParents;
	int base = 0, made = 0;
};

//! After a Separate splits a BSSubIndexTriShape's triangles (tlKeepTriangles keeps the subset for which keep(t)
//! is true, preserving original order), rebuild every segment / subsegment range for the kept subset.
static void separateBuildSegments( NifModel * m, const QModelIndex & iShape, const QVector<bool> & keep )
{
	if ( !m->blockInherits( iShape, "BSSubIndexTriShape" ) )
		return;
	const int origTris = keep.size();
	QVector<int> keptBefore( origTris + 1, 0 );	// keptBefore[t] = # kept in [0, t)
	for ( int t = 0; t < origTris; t++ )
		keptBefore[t + 1] = keptBefore[t] + ( keep[t] ? 1 : 0 );
	auto remap = [&]( const QModelIndex & range ) {
		int s = int( m->get<quint32>( range, "Start Index" ) ) / 3;
		int n = int( m->get<quint32>( range, "Num Primitives" ) );
		s = qBound( 0, s, origTris );
		const int e = qBound( 0, s + n, origTris );
		m->set<quint32>( range, "Start Index", quint32( keptBefore[s] * 3 ) );
		m->set<quint32>( range, "Num Primitives", quint32( keptBefore[e] - keptBefore[s] ) );
	};
	m->setState( BaseModel::Processing );
	QModelIndex iSeg = m->getIndex( iShape, "Segment" );
	for ( int i = 0; i < m->rowCount( iSeg ); i++ ) {
		QModelIndex s = m->getIndex( iSeg, i );
		remap( s );
		QModelIndex iSub = m->getIndex( s, "Sub Segment" );
		for ( int j = 0; j < m->rowCount( iSub ); j++ )
			remap( m->getIndex( iSub, j ) );
	}
	if ( m->getIndex( iShape, "Num Primitives" ).isValid() )
		m->set<quint32>( iShape, "Num Primitives", quint32( keptBefore[origTris] ) );
	m->restoreState();
	m->dataChanged( iShape, iShape );
}

//! Follow a change in triangle count through a BSSubIndexTriShape's segment table.
static void tlSyncSegments( NifModel * m, const QModelIndex & iShape, int oldNT )
{
	if ( !m->blockInherits( iShape, "BSSubIndexTriShape" ) )
		return;
	QModelIndex iSeg = m->getIndex( iShape, "Segment" );
	if ( !iSeg.isValid() || m->rowCount( iSeg ) < 1 )
		return;
	const int nt = m->get<int>( iShape, "Num Triangles" );
	if ( nt < 0 || oldNT < 0 || nt == oldNT )
		return;	// nothing changed: touch nothing

	auto follow = [&]( const QModelIndex & range ) {
		int s = int( m->get<quint32>( range, "Start Index" ) ) / 3;
		int n = int( m->get<quint32>( range, "Num Primitives" ) );
		if ( n > 0 && s + n == oldNT )
			n = nt - s;		// this range covered the tail, so it follows the tail
		s = qBound( 0, s, nt );
		n = qBound( 0, n, nt - s );
		m->set<quint32>( range, "Start Index", quint32( s * 3 ) );
		m->set<quint32>( range, "Num Primitives", quint32( n ) );
	};

	m->setState( BaseModel::Processing );
	for ( int i = 0; i < m->rowCount( iSeg ); i++ ) {
		QModelIndex s = m->getIndex( iSeg, i );
		follow( s );
		QModelIndex iSub = m->getIndex( s, "Sub Segment" );
		for ( int j = 0; j < m->rowCount( iSub ); j++ )
			follow( m->getIndex( iSub, j ) );
	}
	if ( m->getIndex( iShape, "Num Primitives" ).isValid() )
		m->set<quint32>( iShape, "Num Primitives", quint32( nt ) );
	m->restoreState();
	m->dataChanged( iShape, iShape );
}

//! Give a just-cloned shape its OWN skin so a Separate does not leave the two halves sharing one
//! BSSkin::Instance / BoneData (editing one would silently alter the other, and a shared skin instance is a
//! malformed NIF).
static void separateCloneSkin( NifModel * nif, int shapeBlock )
{
	QModelIndex iShape = nif->getBlockIndex( shapeBlock );
	const char * linkName = nif->getLink( iShape, "Skin" ) >= 0 ? "Skin"
		: ( nif->getLink( iShape, "Skin Instance" ) >= 0 ? "Skin Instance" : nullptr );
	if ( !linkName )
		return;
	QModelIndex iInst = tlCloneBlock( nif, nif->getBlockIndex( nif->getLink( iShape, linkName ) ) );
	if ( !iInst.isValid() )
		return;
	for ( const char * child : { "Data", "Skin Partition" } ) {
		const int ref = nif->getLink( iInst, child );
		if ( ref < 0 )
			continue;
		QModelIndex ic = tlCloneBlock( nif, nif->getBlockIndex( ref ) );
		if ( ic.isValid() )
			nif->setLink( iInst, child, nif->getBlockNumber( ic ) );
	}
	nif->setLink( nif->getBlockIndex( shapeBlock ), linkName, nif->getBlockNumber( iInst ) );
}

//! (defined further down, alongside tlDeleteGeometry's compaction) — drop
//! vertices no triangle uses and reindex, so each Separate half is vertex-optimal.
static void tlCompactVertices( NifModel * nif, const QModelIndex & iShape );

//! Union-find root with path halving.
static int tlUfFind( QVector<int> & uf, int a )
{
	while ( uf[a] != a ) {
		uf[a] = uf[uf[a]];
		a = uf[a];
	}
	return a;
}

//! Group a shape's triangles into connected components — Blender's P > By Loose Parts. Returns the component
//! count, or 0 if there is nothing to split.
static int tlLoosePartGroups( NifModel * nif, const QModelIndex & iShape, QVector<int> & group )
{
	QModelIndex iTris = nif->getIndex( iShape, "Triangles" );
	if ( !iTris.isValid() || !nif->getIndex( iShape, "Num Vertices" ).isValid() )
		return 0;
	const int numVerts = nif->get<int>( iShape, "Num Vertices" );
	const int numTris = std::min( nif->get<int>( iShape, "Num Triangles" ), nif->rowCount( iTris ) );
	if ( numTris <= 0 || numVerts <= 0 )
		return 0;

	QVector<int> uf( numVerts );
	for ( int v = 0; v < numVerts; v++ )
		uf[v] = v;
	auto unite = [&uf]( int a, int b ) {
		a = tlUfFind( uf, a );
		b = tlUfFind( uf, b );
		if ( a != b )
			uf[a] = b;
	};

	// weld coincident positions. Buckets are keyed by a mix of the raw float bits
	// and confirmed with an exact compare, so a hash collision cannot weld two
	// vertices that are merely near each other.
	QModelIndex iVD = nif->getIndex( iShape, "Vertex Data" );
	if ( iVD.isValid() && nif->rowCount( iVD ) >= numVerts ) {
		auto bits = []( float f ) {
			quint32 u;
			memcpy( &u, &f, sizeof( u ) );
			return ( u == 0x80000000u ) ? 0u : u;	// -0.0 == 0.0
		};
		QVector<Vector3> pos( numVerts );
		QHash<quint64, QVector<int>> buckets;
		buckets.reserve( numVerts );
		for ( int v = 0; v < numVerts; v++ ) {
			pos[v] = nif->get<Vector3>( nif->getIndex( iVD, v ), "Vertex" );
			const quint64 key = ( quint64( bits( pos[v][0] ) ) * 0x9E3779B97F4A7C15ull )
				^ ( quint64( bits( pos[v][1] ) ) << 21 ) ^ ( quint64( bits( pos[v][2] ) ) << 42 );
			QVector<int> & bucket = buckets[key];
			for ( int other : std::as_const( bucket ) ) {
				if ( pos[other] == pos[v] ) {
					unite( other, v );
					break;
				}
			}
			bucket.append( v );
		}
	}

	QVector<Triangle> tris( numTris );
	for ( int t = 0; t < numTris; t++ ) {
		tris[t] = nif->get<Triangle>( nif->getIndex( iTris, t ) );
		for ( int k = 1; k < 3; k++ )
			if ( tris[t][0] < numVerts && tris[t][k] < numVerts )
				unite( tris[t][0], tris[t][k] );
	}

	group.fill( 0, numTris );
	QHash<int, int> dense;
	for ( int t = 0; t < numTris; t++ ) {
		const int root = ( tris[t][0] < numVerts ) ? tlUfFind( uf, tris[t][0] ) : -1;
		auto it = dense.constFind( root );
		if ( it == dense.constEnd() )
			it = dense.insert( root, dense.size() );
		group[t] = it.value();
	}
	return dense.size();
}

//! Group a shape's triangles by FO4 / SSE sub-index SEGMENT. Returns the count of non-empty segments, or 0 if
//! there is nothing to split.
static int tlSegmentGroups( NifModel * nif, const QModelIndex & iShape, QVector<int> & group )
{
	QModelIndex iTris = nif->getIndex( iShape, "Triangles" );
	QModelIndex iSeg = nif->getIndex( iShape, "Segment" );
	if ( !iTris.isValid() || !iSeg.isValid() )
		return 0;
	const int numTris = std::min( nif->get<int>( iShape, "Num Triangles" ), nif->rowCount( iTris ) );
	const int numSeg = nif->rowCount( iSeg );
	if ( numTris <= 0 || numSeg < 2 )
		return 0;

	QVector<int> slot( numTris, -1 );
	for ( int i = 0; i < numSeg; i++ ) {
		QModelIndex s = nif->getIndex( iSeg, i );
		const int start = int( nif->get<quint32>( s, "Start Index" ) ) / 3;
		const int n = int( nif->get<quint32>( s, "Num Primitives" ) );
		for ( int t = std::max( 0, start ); t < start + n && t < numTris; t++ )
			if ( slot[t] < 0 )
				slot[t] = i;
	}

	group.fill( 0, numTris );
	QHash<int, int> dense;
	for ( int t = 0; t < numTris; t++ )
		if ( slot[t] >= 0 && !dense.contains( slot[t] ) )
			dense.insert( slot[t], dense.size() );
	for ( int t = 0; t < numTris; t++ )
		group[t] = ( slot[t] >= 0 ) ? dense.value( slot[t] ) : 0;
	return dense.size();
}

GLView::SeparateResult GLView::separateShapes( const QVector<int> & shapes,
	const std::function<int( int, QVector<int> & )> & grouper, const QString & opName )
{
	SeparateResult res;
	if ( !model )
		return res;

	// in-place undo per shape: a pure state-capture command (empty apply) snapshots the source arrays, then
	// the append command runs the actual separate — undo removes the clones (+ their null child links) and
	// restores the source.
	const bool inPlaceU = ( model->undoStack != nullptr );
	auto lastNew = std::make_shared<int>( -1 );
	if ( inPlaceU )
		model->undoStack->beginMacro( opName );
	for ( int sb : shapes ) {
		QModelIndex iShape = model->getBlockIndex( sb );
		if ( !model->blockInherits( iShape, "BSTriShape" ) )
			continue;
		QVector<int> group;
		const int nGroups = grouper( sb, group );
		if ( nGroups < 2 || group.isEmpty() )
			continue;	// one piece, or nothing selected (Blender no-ops)

		// counted here rather than in the closure: the closure re-runs on every
		// redo, and a running total inside it would double on the second one
		QVector<int> perGroup( nGroups, 0 );
		for ( int g : std::as_const( group ) )
			if ( g >= 0 && g < nGroups )
				perGroup[g]++;
		for ( int g = 1; g < nGroups; g++ ) {
			res.moved += perGroup[g];
			if ( perGroup[g] > 0 )
				res.newObjects++;
		}

		auto parents = std::make_shared<QVector<int>>();
		auto applySplit = [this, sb, group, nGroups, perGroup, parents, lastNew]() {
			const int nTris = group.size();
			// every clone is taken from the UNTRIMMED source, so the source is
			// trimmed last, after the final clone has copied it
			for ( int g = 1; g < nGroups; g++ ) {
				if ( perGroup[g] == 0 )
					continue;
				const int nNew = tlCloneShapeWithProps( model, sb );
				if ( nNew < 0 )
					continue;
				const int parentNum = model->getParent( sb );
				if ( parentNum >= 0 ) {
					blockLink( model, model->getBlockIndex( parentNum ), model->getBlockIndex( nNew ) );
					parents->append( parentNum );
				}
				const QString nm = model->get<QString>( model->getBlockIndex( sb ), "Name" );
				model->set<QString>( model->getBlockIndex( nNew ), "Name", tlUniqueNodeName( model, nm ) );
				QVector<bool> mine( nTris );
				for ( int t = 0; t < nTris; t++ )
					mine[t] = ( group[t] == g );
				tlKeepTriangles( model, model->getBlockIndex( nNew ),
					[&mine]( int t ) { return t < mine.size() && mine[t]; } );
				// Skinned split: the clone must not share the original's skin, and
				// both halves' sub-index segment ranges must be rebuilt for their new
				// triangle subset (tlKeepTriangles leaves the old ranges stale).
				separateCloneSkin( model, nNew );
				separateBuildSegments( model, model->getBlockIndex( nNew ), mine );
				// vertex-optimal finish: drop the verts each half no longer uses. Done
				// after the segment rebuild — compaction only reindexes triangle corners,
				// never triangle order/count, so the triangle-space segment ranges hold.
				tlCompactVertices( model, model->getBlockIndex( nNew ) );
				*lastNew = nNew;
			}
			QVector<bool> keepSrc( nTris );
			for ( int t = 0; t < nTris; t++ )
				keepSrc[t] = ( group[t] == 0 );
			tlKeepTriangles( model, model->getBlockIndex( sb ),
				[&keepSrc]( int t ) { return t >= keepSrc.size() || keepSrc[t]; } );
			separateBuildSegments( model, model->getBlockIndex( sb ), keepSrc );
			tlCompactVertices( model, model->getBlockIndex( sb ) );
		};
		if ( inPlaceU ) {
			{
				// applySplit (below) rebuilds both halves' ranges exactly via
				// separateBuildSegments; this command only snapshots for undo
				auto * cmd = new TlShapeStateCommand( model, iShape,
					opName, std::function<void()>() );
				cmd->segExact = true;
				model->undoStack->push( cmd );
			}
			model->undoStack->push( new TlBlockAppendCommand( model, opName, applySplit, parents ) );
		} else {
			applySplit();
		}
	}
	if ( inPlaceU )
		model->undoStack->endMacro();
	res.lastNew = *lastNew;
	return res;
}

QVector<int> GLView::separateTargetShapes() const
{
	QVector<int> v( editShapeBlocks.begin(), editShapeBlocks.end() );
	std::sort( v.begin(), v.end() );
	return v;
}

void GLView::finishSeparate( const SeparateResult & r )
{
	setEditMode( false );
	pickedElems.clear();
	if ( r.lastNew >= 0 ) {
		syncObjectSelection( r.lastNew );
		emit clicked( model->getBlockIndex( r.lastNew ) );
	}
	modelChanged();
}

int GLView::separateGroupsPreview( bool loose )
{
	if ( !model )
		return 0;
	int newObjects = 0;
	for ( int sb : separateTargetShapes() ) {
		QModelIndex iShape = model->getBlockIndex( sb );
		if ( !model->blockInherits( iShape, "BSTriShape" ) )
			continue;
		QVector<int> group;
		const int n = loose ? tlLoosePartGroups( model, iShape, group )
			: tlSegmentGroups( model, iShape, group );
		if ( n > 1 )
			newObjects += n - 1;
	}
	return newObjects;
}

void GLView::separateByGroups( bool loose )
{
	if ( !model || !editMode )
		return;
	auto grouper = [this, loose]( int sb, QVector<int> & group ) {
		QModelIndex iShape = model->getBlockIndex( sb );
		return loose ? tlLoosePartGroups( model, iShape, group )
			: tlSegmentGroups( model, iShape, group );
	};
	const SeparateResult r = separateShapes( separateTargetShapes(), grouper,
		loose ? tr( "Separate by loose parts" ) : tr( "Separate by segment" ) );
	if ( r.newObjects == 0 ) {
		emit gizmoStatus( loose ? tr( "Every edited mesh is a single connected piece" )
			: tr( "No sub-index segments to separate by" ) );
		return;
	}
	finishSeparate( r );
	emit gizmoStatus( loose
		? tr( "Separated %n loose part(s) into new objects", nullptr, r.newObjects + 1 )
		: tr( "Separated %n segment(s) into new objects", nullptr, r.newObjects + 1 ) );
}

void GLView::separateSelection()
{
	if ( !model || !editMode || pickedElems.isEmpty() )
		return;

	QHash<int, QSet<int>> selVerts = pickedVertexRefs();
	QHash<int, QSet<int>> selFaces;
	for ( const auto & pe : pickedElems )
		if ( pe.type == 3 && pe.shapeBlock >= 0 )
			selFaces[pe.shapeBlock].insert( pe.e0 );

	QSet<int> shapeSet;
	for ( int k : selVerts.keys() )
		shapeSet.insert( k );
	for ( int k : selFaces.keys() )
		shapeSet.insert( k );
	QVector<int> shapes( shapeSet.begin(), shapeSet.end() );
	std::sort( shapes.begin(), shapes.end() );

	// group 1 = the selected triangles (they move to the new shape), group 0 = the
	// rest (they stay). A face pick selects its triangle outright; a vertex pick
	// selects a triangle only when it holds all three corners, as Blender does.
	auto grouper = [this, &selVerts, &selFaces]( int sb, QVector<int> & group ) {
		QModelIndex iShape = model->getBlockIndex( sb );
		QModelIndex iTris = model->getIndex( iShape, "Triangles" );
		if ( !iTris.isValid() )
			return 0;
		const int numTris = std::min( model->get<int>( iShape, "Num Triangles" ),
			model->rowCount( iTris ) );
		const QSet<int> & sv = selVerts.value( sb );
		const QSet<int> & sf = selFaces.value( sb );
		group.fill( 0, numTris );
		int sepCount = 0;
		for ( int t = 0; t < numTris; t++ ) {
			Triangle tri = model->get<Triangle>( model->getIndex( iTris, t ) );
			const bool s = sf.contains( t ) || ( !sv.isEmpty()
				&& sv.contains( tri[0] ) && sv.contains( tri[1] ) && sv.contains( tri[2] ) );
			group[t] = s ? 1 : 0;
			if ( s )
				sepCount++;
		}
		// nothing to split, or everything (Blender no-ops on both)
		return ( sepCount == 0 || sepCount == numTris ) ? 0 : 2;
	};

	const SeparateResult r = separateShapes( shapes, grouper, tr( "Separate selection" ) );
	if ( r.moved == 0 ) {
		emit gizmoStatus( tr( "Nothing to separate (select part of the mesh)" ) );
		return;
	}
	finishSeparate( r );
	emit gizmoStatus( tr( "Separated %1 triangle(s) into a new object" ).arg( r.moved ) );
}

void GLView::duplicateSelection()
{
	if ( editMode ) {
		duplicateElements();
		return;
	}
	if ( !model || objSelection.isEmpty() )
		return;

	// in-place undo: the duplicate only APPENDS blocks (shape + property
	// clones); undo removes them and prunes the null child links the removal
	// leaves behind — no model reload, no flash
	const QSet<int> sel = objSelection;	// the closure's own copy: same
										// iteration order on every redo
	auto parents = std::make_shared<QVector<int>>();
	auto madeShapes = std::make_shared<QVector<int>>();
	auto createDup = [this, sel, parents, madeShapes]() {
		madeShapes->clear();
		for ( int sb : sel ) {
			QModelIndex iS = model->getBlockIndex( sb );
			if ( !model->blockInherits( iS, "BSTriShape" ) )
				continue;	// v1: geometry duplicate (branch duplicate is future)
			int nNew = tlCloneShapeWithProps( model, sb );
			if ( nNew < 0 )
				continue;
			int parentNum = model->getParent( sb );
			if ( parentNum >= 0 ) {
				blockLink( model, model->getBlockIndex( parentNum ), model->getBlockIndex( nNew ) );
				parents->append( parentNum );
			}
			QString nm = model->get<QString>( model->getBlockIndex( sb ), "Name" );
			model->set<QString>( model->getBlockIndex( nNew ), "Name", tlUniqueNodeName( model, nm ) );
			madeShapes->append( nNew );
		}
	};
	if ( model->undoStack )
		model->undoStack->push( new TlBlockAppendCommand( model, tr( "Duplicate" ), createDup, parents ) );
	else
		createDup();
	QVector<int> newBlocks = *madeShapes;

	if ( newBlocks.isEmpty() ) {
		emit gizmoStatus( tr( "Nothing to duplicate (select a mesh)" ) );
		return;
	}

	// select the duplicates and immediately start a move gesture (Blender):
	// cancelling the move leaves the copies at the original position, selected
	objSelection.clear();
	for ( int b : newBlocks )
		objSelection.insert( b );
	objActive = newBlocks.last();
	scene->currentBlock = model->getBlockIndex( objActive );
	scene->currentIndex = QModelIndex( scene->currentBlock );
	emit objectSelectionChanged();
	modelChanged();
	gizmoBegin( 1 );
	emit gizmoStatus( tr( "Duplicated %1 mesh(es) - move, or Esc to leave in place" ).arg( newBlocks.size() ) );
}

//! Recursively copy every leaf value from one item subtree to another with an
//! identical structure (used to append a vertex-data element verbatim).
static void tlCopyItemValues( NifModel * nif, const QModelIndex & src, const QModelIndex & dst )
{
	int rc = nif->rowCount( src );
	// A freshly grown BSVertexData row leaves its #ARG#-conditional sub-arrays (Bone Weights/Bone Indices)
	// 0-length until a deferred cascade.
	if ( rc > 0 && rc != nif->rowCount( dst ) && nif->isArray( dst ) )
		nif->updateArraySize( dst );
	if ( rc > 0 && rc == nif->rowCount( dst ) ) {
		for ( int r = 0; r < rc; r++ )
			tlCopyItemValues( nif, nif->getIndex( src, r ), nif->getIndex( dst, r ) );
	} else {
		nif->setIndexValue( dst, nif->getValue( src ) );
	}
}

//! Is this transform close enough to identity that appending verts verbatim
//! (no transform) is exact? (the seamless separate->join round-trip case)
static bool tlNearIdentity( const Transform & t )
{
	if ( t.translation.length() > 1.0e-4f || std::fabs( t.scale - 1.0f ) > 1.0e-4f )
		return false;
	for ( int i = 0; i < 3; i++ )
		for ( int j = 0; j < 3; j++ )
			if ( std::fabs( t.rotation( i, j ) - ( i == j ? 1.0f : 0.0f ) ) > 1.0e-4f )
				return false;
	return true;
}

//! Recompute a BSTriShape's bounding sphere from its vertex positions.
static void tlUpdateBounds( NifModel * nif, const QModelIndex & iShape )
{
	QModelIndex iBound = nif->getIndex( iShape, "Bounding Sphere" );
	QModelIndex iVD = nif->getIndex( iShape, "Vertex Data" );
	if ( !iBound.isValid() || !iVD.isValid() )
		return;
	int nv = nif->rowCount( iVD );
	if ( nv <= 0 )
		return;
	Vector3 mn, mx;
	for ( int i = 0; i < nv; i++ ) {
		Vector3 v = nif->get<Vector3>( nif->getIndex( iVD, i ), "Vertex" );
		if ( i == 0 ) {
			mn = mx = v;
		} else {
			for ( int c = 0; c < 3; c++ ) {
				mn[c] = std::min( mn[c], v[c] );
				mx[c] = std::max( mx[c], v[c] );
			}
		}
	}
	Vector3 c = ( mn + mx ) * 0.5f;
	float r = 0.0f;
	for ( int i = 0; i < nv; i++ )
		r = std::max( r, ( nif->get<Vector3>( nif->getIndex( iVD, i ), "Vertex" ) - c ).length() );
	nif->set<Vector3>( iBound, "Center", c );
	nif->set<float>( iBound, "Radius", r );
}

//! Drop vertices that no triangle references and compact the packed vertex array, reindexing the triangles —
//! the vertex-optimal finish for a Separate (mirrors the compaction tlDeleteGeometry does in Faces mode).
static void tlCompactVertices( NifModel * nif, const QModelIndex & iShape )
{
	QModelIndex iVD = nif->getIndex( iShape, "Vertex Data" );
	QModelIndex iTris = nif->getIndex( iShape, "Triangles" );
	if ( !iVD.isValid() || !iTris.isValid() || !nif->getIndex( iShape, "Num Vertices" ).isValid() )
		return;
	const int numVerts = nif->get<int>( iShape, "Num Vertices" );
	const int numTris = std::min( nif->get<int>( iShape, "Num Triangles" ), nif->rowCount( iTris ) );

	QVector<bool> used( numVerts, false );
	for ( int t = 0; t < numTris; t++ ) {
		Triangle tri = nif->get<Triangle>( nif->getIndex( iTris, t ) );
		for ( int k = 0; k < 3; k++ )
			if ( tri[k] < numVerts )
				used[tri[k]] = true;
	}
	QVector<int> remap( numVerts, -1 );
	int newN = 0;
	for ( int v = 0; v < numVerts; v++ )
		if ( used[v] )
			remap[v] = newN++;
	if ( newN == numVerts )
		return;	// nothing orphaned

	const int dataSize = nif->get<int>( iShape, "Data Size" );
	const int stride = ( numVerts > 0 ) ? ( dataSize - numTris * 6 ) / numVerts : 0;

	nif->setState( BaseModel::Processing );
	// forward compaction: the new index is always <= the old one, so copying in
	// increasing order never clobbers a slot still to be read
	for ( int v = 0; v < numVerts; v++ )
		if ( remap[v] >= 0 && remap[v] != v )
			tlCopyItemValues( nif, nif->getIndex( iVD, v ), nif->getIndex( iVD, remap[v] ) );
	nif->set<int>( iShape, "Num Vertices", newN );
	nif->updateArraySize( iVD );
	for ( int t = 0; t < numTris; t++ ) {
		Triangle tri = nif->get<Triangle>( nif->getIndex( iTris, t ) );
		for ( int k = 0; k < 3; k++ )
			tri[k] = quint16( ( tri[k] < numVerts && remap[tri[k]] >= 0 ) ? remap[tri[k]] : 0 );
		nif->set<Triangle>( nif->getIndex( iTris, t ), tri );
	}
	if ( stride > 0 )
		nif->set<int>( iShape, "Data Size", newN * stride + numTris * 6 );
	tlUpdateBounds( nif, iShape );
	nif->restoreState();
	nif->dataChanged( iShape, iShape );
}

//! Blender-style delete on one shape. V = selected vertices (edge/face picks contribute their corners), F =
//! explicitly face-picked triangle indices.
static void tlDeleteGeometry( NifModel * nif, const QModelIndex & iShape,
                              const QSet<int> & V, const QSet<int> & F, int mode,
                              int & removedTris, int & removedVerts,
                              QVector<int> & outRemap, bool & outVertsRemoved )
{
	// triangle source: BSTriShape stores them inline, legacy in the Data block
	QModelIndex iTris = nif->getIndex( iShape, "Triangles" );
	bool bsShape = iTris.isValid() && nif->getIndex( iShape, "Num Triangles" ).isValid();
	QModelIndex iTrisArr = iTris;
	QModelIndex iCountBlock = iShape;
	if ( !bsShape ) {
		QModelIndex iData = nif->getBlockIndex( nif->getLink( iShape, "Data" ) );
		iTrisArr = nif->getIndex( iData, "Triangles" );
		iCountBlock = iData;
		if ( !iTrisArr.isValid() )
			return;
	}

	int numTris = std::min( nif->get<int>( iCountBlock, "Num Triangles" ), nif->rowCount( iTrisArr ) );
	QVector<Triangle> tris;
	tris.reserve( numTris );
	for ( int t = 0; t < numTris; t++ )
		tris.append( nif->get<Triangle>( nif->getIndex( iTrisArr, t ) ) );

	auto cornersIn = [&]( const Triangle & tri ) {
		return int( V.contains( tri[0] ) ) + int( V.contains( tri[1] ) ) + int( V.contains( tri[2] ) );
	};

	QVector<Triangle> keptTris;
	QVector<bool> keepMask( numTris, false );
	for ( int t = 0; t < numTris; t++ ) {
		const Triangle & tri = tris.at( t );
		bool remove;
		switch ( mode ) {
		case 0:	remove = cornersIn( tri ) > 0;  break;	// Vertices: any corner
		case 1:	remove = cornersIn( tri ) >= 2; break;	// Edges: a selected edge
		default:	remove = F.contains( t ) || cornersIn( tri ) == 3; break;	// Faces
		}
		if ( !remove ) {
			keptTris.append( tri );
			keepMask[t] = true;
		}
	}
	removedTris += numTris - keptTris.size();

	bool removeLoose = ( mode == 2 );	// Faces removes orphaned verts (Blender)
	const QSet<int> & explicitDrop = ( mode == 0 ) ? V : QSet<int>();

	QModelIndex iVD = nif->getIndex( iShape, "Vertex Data" );
	if ( bsShape && iVD.isValid() ) {
		int numVerts = nif->get<int>( iShape, "Num Vertices" );
		int dataSize = nif->get<int>( iShape, "Data Size" );
		int stride = ( numVerts > 0 ) ? ( dataSize - numTris * 6 ) / numVerts : 0;

		QSet<int> used;
		for ( const Triangle & tri : keptTris ) {
			used.insert( tri[0] ); used.insert( tri[1] ); used.insert( tri[2] );
		}
		QVector<int> remap( numVerts, -1 );
		int newN = 0;
		for ( int v = 0; v < numVerts; v++ ) {
			if ( explicitDrop.contains( v ) )
				continue;
			if ( removeLoose && !used.contains( v ) )
				continue;
			remap[v] = newN++;
		}
		removedVerts += numVerts - newN;
		outRemap = remap;
		outVertsRemoved = ( newN != numVerts );

		if ( newN != numVerts ) {
			// forward compaction: the new index is always <= the old one, so
			// copying in increasing order never clobbers a slot still to be read
			for ( int v = 0; v < numVerts; v++ ) {
				int j = remap[v];
				if ( j >= 0 && j != v )
					tlCopyItemValues( nif, nif->getIndex( iVD, v ), nif->getIndex( iVD, j ) );
			}
			nif->set<int>( iShape, "Num Vertices", newN );
			nif->updateArraySize( iVD );
		}

		nif->set<int>( iShape, "Num Triangles", keptTris.size() );
		nif->updateArraySize( iTrisArr );
		for ( int t = 0; t < keptTris.size(); t++ ) {
			const Triangle & tri = keptTris.at( t );
			int a = ( remap[tri[0]] < 0 ) ? 0 : remap[tri[0]];
			int b = ( remap[tri[1]] < 0 ) ? 0 : remap[tri[1]];
			int c = ( remap[tri[2]] < 0 ) ? 0 : remap[tri[2]];
			nif->set<Triangle>( nif->getIndex( iTrisArr, t ), Triangle( a, b, c ) );
		}
		if ( stride > 0 )
			nif->set<int>( iShape, "Data Size", newN * stride + keptTris.size() * 6 );

		// FO4 segment ranges address triangles by position: without this the
		// slots keep describing faces the delete just removed
		separateBuildSegments( nif, iShape, keepMask );

		tlUpdateBounds( nif, iShape );
	} else {
		// legacy NiTriShapeData: drop triangles only, leave verts in place
		nif->set<int>( iCountBlock, "Num Triangles", keptTris.size() );
		if ( nif->getIndex( iCountBlock, "Num Triangle Points" ).isValid() )
			nif->set<int>( iCountBlock, "Num Triangle Points", keptTris.size() * 3 );
		nif->updateArraySize( iTrisArr );
		for ( int t = 0; t < keptTris.size(); t++ )
			nif->set<Triangle>( nif->getIndex( iTrisArr, t ), keptTris.at( t ) );
	}
}

//! Keep a shape's skin data consistent after a delete (mirrors NifSkope's own spRemoveWasteVertices): remap
//! NiSkinData bone vertex-weight indices through the vertex remap, and return the block number of a now-stale
//! NiSkinPartition for the caller to remove (or -1).
static int tlSkinResync( NifModel * nif, const QModelIndex & iShape,
                         const QVector<int> & remap, bool vertsRemoved )
{
	QModelIndex iSkinInst = nif->getBlockIndex( nif->getLink( iShape, "Skin Instance" ) );
	if ( !iSkinInst.isValid() )
		iSkinInst = nif->getBlockIndex( nif->getLink( iShape, "Skin" ) );
	QModelIndex iSkinData = nif->getBlockIndex( nif->getLink( iSkinInst, "Data" ), "NiSkinData" );

	// NiSkinData: per-bone vertex-weight lists index shape vertices; drop weights
	// for deleted verts and reindex the survivors through the remap
	if ( vertsRemoved && iSkinData.isValid() ) {
		QModelIndex iBones = nif->getIndex( iSkinData, "Bone List" );
		for ( int b = 0; b < nif->rowCount( iBones ); b++ ) {
			QModelIndex iBone = nif->getIndex( iBones, b );
			QModelIndex iWeights = nif->getIndex( iBone, "Vertex Weights" );
			QVector<QPair<int, float>> kept;
			for ( int w = 0; w < nif->rowCount( iWeights ); w++ ) {
				QModelIndex iw = nif->getIndex( iWeights, w );
				int idx = nif->get<int>( iw, "Index" );
				if ( idx >= 0 && idx < remap.size() && remap[idx] >= 0 )
					kept.append( qMakePair( remap[idx], nif->get<float>( iw, "Weight" ) ) );
			}
			nif->set<int>( iBone, "Num Vertices", kept.size() );
			nif->updateArraySize( iWeights );
			for ( int w = 0; w < kept.size(); w++ ) {
				nif->set<int>( nif->getIndex( iWeights, w ), "Index", kept[w].first );
				nif->set<float>( nif->getIndex( iWeights, w ), "Weight", kept[w].second );
			}
		}
	}

	// NiSkinPartition: its vertex maps + triangles are now stale. Rebuilding one
	// correctly is non-trivial, so (like spRemoveWasteVertices) drop it and let
	// the user regenerate with the "Make Skin Partition" spell.
	QModelIndex iSkinPart = nif->getBlockIndex( nif->getLink( iSkinInst, "Skin Partition" ), "NiSkinPartition" );
	if ( !iSkinPart.isValid() )
		iSkinPart = nif->getBlockIndex( nif->getLink( iSkinData, "Skin Partition" ), "NiSkinPartition" );
	return iSkinPart.isValid() ? nif->getBlockNumber( iSkinPart ) : -1;
}

void GLView::deleteGeometry( int mode )
{
	if ( !model || pickedElems.isEmpty() )
		return;

	QHash<int, QSet<int>> vertsByShape = pickedVertexRefs();
	QHash<int, QSet<int>> faceTris;
	for ( const auto & pe : pickedElems )
		if ( pe.type == 3 && pe.shapeBlock >= 0 )
			faceTris[pe.shapeBlock].insert( pe.e0 );

	QSet<int> shapes;
	for ( int k : vertsByShape.keys() )
		shapes.insert( k );
	for ( int k : faceTris.keys() )
		shapes.insert( k );
	if ( shapes.isEmpty() )
		return;

	int removedTris = 0, removedVerts = 0;
	QVector<int> partitions;

	// in-place undo whenever no shape carries legacy skin blocks: for pure
	// FO4 BSTriShapes tlSkinResync provably no-ops (skin is inline in Vertex
	// Data) and no block is removed, so a per-shape TlShapeStateCommand
	// restores everything — no model reload, no flash on Ctrl+Z
	bool inPlace = ( model->undoStack != nullptr );
	for ( int sb : shapes ) {
		QModelIndex iShape = model->getBlockIndex( sb );
		if ( !model->blockInherits( iShape, "BSTriShape" ) ) {
			inPlace = false;
			break;
		}
		QModelIndex iSI = model->getBlockIndex( model->getLink( iShape, "Skin Instance" ) );
		if ( !iSI.isValid() )
			iSI = model->getBlockIndex( model->getLink( iShape, "Skin" ) );
		if ( iSI.isValid()
			&& ( model->getBlockIndex( model->getLink( iSI, "Data" ), "NiSkinData" ).isValid()
				|| model->getBlockIndex( model->getLink( iSI, "Skin Partition" ), "NiSkinPartition" ).isValid() ) ) {
			inPlace = false;
			break;
		}
	}

	if ( inPlace ) {
		auto remT = std::make_shared<int>( 0 );
		auto remV = std::make_shared<int>( 0 );
		model->undoStack->beginMacro( tr( "Delete" ) );
		for ( int sb : shapes ) {
			QModelIndex iShape = model->getBlockIndex( sb );
			const QSet<int> sv = vertsByShape.value( sb );
			const QSet<int> sf = faceTris.value( sb );
			const QPersistentModelIndex pShape( iShape );
			auto applyDel = [this, pShape, sv, sf, mode, remT, remV]() {
				QModelIndex iS( pShape );
				if ( !iS.isValid() )
					return;
				// Processing suppresses the per-leaf dataChanged storm (the
				// compaction is thousands of value writes)
				model->setState( BaseModel::Processing );
				QVector<int> remap;
				bool vertsRemoved = false;
				tlDeleteGeometry( model, iS, sv, sf, mode, *remT, *remV, remap, vertsRemoved );
				model->restoreState();
				model->dataChanged( QModelIndex( iS ), QModelIndex( iS ) );
			};
			{
				// tlDeleteGeometry rebuilds the segment ranges exactly from its keep
				// mask, so redo() must not run the count-only fallback over the result
				auto * cmd = new TlShapeStateCommand( model, iShape, tr( "Delete" ), applyDel );
				cmd->segExact = true;
				model->undoStack->push( cmd );
			}
		}
		model->undoStack->endMacro();
		removedTris = *remT;
		removedVerts = *remV;
	} else
	nifSnapshotOp( model, tr( "Delete" ), [&]() {
		// Processing suppresses the per-leaf dataChanged storm: compacting the packed vertex array is
		// thousands of value writes, and live views (UV editor reload, Block Details) reacting to EVERY one
		// froze the app for ~10 s per deleted vertex on a 3k-vert mesh.
		model->setState( BaseModel::Processing );
		for ( int sb : shapes ) {
			QModelIndex iShape = model->getBlockIndex( sb );
			QVector<int> remap;
			bool vertsRemoved = false;
			tlDeleteGeometry( model, iShape, vertsByShape.value( sb ), faceTris.value( sb ),
			                  mode, removedTris, removedVerts, remap, vertsRemoved );
			int part = tlSkinResync( model, iShape, remap, vertsRemoved );
			if ( part >= 0 && !partitions.contains( part ) )
				partitions.append( part );
		}
		model->restoreState();
		for ( int sb : shapes ) {
			QModelIndex iS = model->getBlockIndex( sb );
			if ( iS.isValid() )
				model->dataChanged( iS, iS );
		}
		// remove now-stale skin partitions last, highest block number first so
		// the block numbers still in flight above don't shift under us
		std::sort( partitions.begin(), partitions.end(), std::greater<int>() );
		for ( int p : partitions )
			model->removeNiBlock( p );
	} );

	QString msg = ( removedVerts > 0 )
		? tr( "Deleted %1 vertices, %2 triangles" ).arg( removedVerts ).arg( removedTris )
		: tr( "Deleted %1 triangles" ).arg( removedTris );
	if ( !partitions.isEmpty() )
		msg += tr( " — stale skin partition removed (regenerate with Make Skin Partition)" );
	emit gizmoStatus( msg );
	pickedElems.clear();
	modelChanged();
}

//! union-find root with path compression
static int tlFindRoot( QVector<int> & p, int x )
{
	while ( p[x] != x ) {
		p[x] = p[p[x]];
		x = p[x];
	}
	return x;
}

void GLView::showMergeMenu()
{
	if ( !editMode || pickedElems.isEmpty() ) {
		emit gizmoStatus( tr( "Merge needs a vertex selection in edit mode" ) );
		return;
	}
	AutoCloseMenu m;
	m.addSection( tr( "Merge" ) );
	QAction * aCenter = m.addAction( tr( "At Center" ) );
	QAction * aCursor = m.addAction( tr( "At Cursor" ) );
	m.addSeparator();
	QAction * aDist = m.addAction( tr( "By Distance…" ) );
	QAction * r = m.exec( QCursor::pos() );
	if ( r == aCenter )
		mergeVertices( 0 );
	else if ( r == aCursor )
		mergeVertices( 1 );
	else if ( r == aDist )
		// merge tiny by default; the redo panel is where you dial the distance up
		mergeVertices( 2, lastMergeDistance );
}

//! Per-shape merge body shared by the in-place and snapshot undo paths.
//! haveTarget/targetLocal is the precomputed local-space cursor position for
//! At Cursor mode (resolved at arm time so a later redo stays deterministic).
static void tlMergeShapeVerts( NifModel * model, const QModelIndex & iShape,
	const QVector<int> & selList, int mode, float threshold,
	bool haveTarget, const Vector3 & targetLocal, int & mergedVerts, int & removedTris )
{
	QModelIndex iVD = model->getIndex( iShape, "Vertex Data" );
	QModelIndex iTris = model->getIndex( iShape, "Triangles" );
	if ( !iVD.isValid() || !iTris.isValid() || selList.size() < 1 )
		return;	// BSTriShape only (legacy meshes not welded here)
	int numVerts = model->get<int>( iShape, "Num Vertices" );
	int numTris = model->get<int>( iShape, "Num Triangles" );
	int dataSize = model->get<int>( iShape, "Data Size" );
	int stride = ( numVerts > 0 ) ? ( dataSize - numTris * 6 ) / numVerts : 0;
	auto localPos = [&]( int i ) { return model->get<Vector3>( model->getIndex( iVD, i ), "Vertex" ); };

	// union-find over the selected verts: which ones weld together
	QVector<int> parent( numVerts );
	for ( int i = 0; i < numVerts; i++ )
		parent[i] = i;

	if ( mode == 0 || mode == 1 ) {
		// At Center / At Cursor: all selected verts collapse to one
		int rep = selList[0];
		for ( int i : selList )
			rep = std::min( rep, i );
		for ( int i : selList )
			parent[i] = rep;
		Vector3 np;
		if ( haveTarget ) {
			np = targetLocal;
		} else {
			for ( int i : selList )
				np += localPos( i );
			np = np / float( selList.size() );
		}
		tlSetVertexLocal( model, iShape, rep, np );
	} else {
		// By Distance: union verts within the threshold, weld each group
		// to its average position
		for ( int a = 0; a < selList.size(); a++ )
			for ( int b = a + 1; b < selList.size(); b++ ) {
				if ( ( localPos( selList[a] ) - localPos( selList[b] ) ).length() <= threshold ) {
					int ra = tlFindRoot( parent, selList[a] ), rb = tlFindRoot( parent, selList[b] );
					if ( ra != rb )
						parent[std::max( ra, rb )] = std::min( ra, rb );
				}
			}
		QHash<int, QVector<int>> groups;
		for ( int i : selList )
			groups[tlFindRoot( parent, i )].append( i );
		for ( auto g = groups.constBegin(); g != groups.constEnd(); ++g ) {
			Vector3 avg;
			for ( int i : g.value() )
				avg += localPos( i );
			avg = avg / float( g.value().size() );
			tlSetVertexLocal( model, iShape, g.key(), avg );
		}
	}

	// weld[i] = the surviving vertex i collapses into
	QVector<int> remap( numVerts, -1 );
	int newN = 0;
	for ( int i = 0; i < numVerts; i++ )
		if ( tlFindRoot( parent, i ) == i )
			remap[i] = newN++;			// this vertex survives
	for ( int i = 0; i < numVerts; i++ )
		remap[i] = remap[tlFindRoot( parent, i )];
	mergedVerts += numVerts - newN;

	// compact the vertex array (forward copy: survivor new index <= old)
	if ( newN != numVerts ) {
		for ( int i = 0; i < numVerts; i++ ) {
			int j = remap[i];
			if ( tlFindRoot( parent, i ) == i && j != i )
				tlCopyItemValues( model, model->getIndex( iVD, i ), model->getIndex( iVD, j ) );
		}
		model->set<int>( iShape, "Num Vertices", newN );
		model->updateArraySize( iVD );
	}

	// rewrite triangles, dropping ones gone degenerate after the weld
	QVector<Triangle> kept;
	for ( int t = 0; t < numTris && t < model->rowCount( iTris ); t++ ) {
		Triangle tri = model->get<Triangle>( model->getIndex( iTris, t ) );
		int a = remap[tri[0]], b = remap[tri[1]], c = remap[tri[2]];
		if ( a == b || b == c || a == c )
			continue;
		kept.append( Triangle( a, b, c ) );
	}
	removedTris += numTris - kept.size();
	model->set<int>( iShape, "Num Triangles", kept.size() );
	model->updateArraySize( iTris );
	for ( int t = 0; t < kept.size(); t++ )
		model->set<Triangle>( model->getIndex( iTris, t ), kept[t] );
	if ( stride > 0 )
		model->set<int>( iShape, "Data Size", newN * stride + kept.size() * 6 );

	tlUpdateBounds( model, iShape );
	tlSkinResync( model, iShape, remap, newN != numVerts );
}

void GLView::mergeVertices( int mode, float threshold )
{
	if ( !model || !editMode || pickedElems.isEmpty() )
		return;
	QVector<PickedElement> seed = pickedElems;	// restored by the redo panel
	QHash<int, QSet<int>> byShape = pickedVertexRefs();
	if ( byShape.isEmpty() )
		return;

	int mergedVerts = 0, removedTris = 0;

	// per-shape inputs precomputed so redo closures stay deterministic (the
	// cursor target is resolved NOW; a later cursor move must not change redo)
	struct MergeJob { int sb; QVector<int> selList; bool haveTarget = false; Vector3 targetLocal; };
	QVector<MergeJob> jobs;
	bool inPlace = ( model->undoStack != nullptr );
	for ( auto it = byShape.constBegin(); it != byShape.constEnd(); ++it ) {
		MergeJob j;
		j.sb = it.key();
		j.selList = QVector<int>( it.value().constBegin(), it.value().constEnd() );
		std::sort( j.selList.begin(), j.selList.end() );
		j.haveTarget = ( mode == 1 );
		if ( j.haveTarget ) {
			Node * n = shapeForBlock( j.sb );
			Transform wt = n ? shapeRenderTrans( n ) : Transform();
			float sc = ( wt.scale != 0.0f ) ? wt.scale : 1.0f;
			j.targetLocal = wt.rotation.inverted() * ( ( cursorPos - wt.translation ) * ( 1.0f / sc ) );
		}
		QModelIndex iShape = model->getBlockIndex( j.sb );
		// legacy NiSkinData / partitions: the resync writes outside the shape
		// and would not be captured in place
		QModelIndex iSI = model->getBlockIndex( model->getLink( iShape, "Skin Instance" ) );
		if ( !iSI.isValid() )
			iSI = model->getBlockIndex( model->getLink( iShape, "Skin" ) );
		if ( iSI.isValid()
			&& ( model->getBlockIndex( model->getLink( iSI, "Data" ), "NiSkinData" ).isValid()
				|| model->getBlockIndex( model->getLink( iSI, "Skin Partition" ), "NiSkinPartition" ).isValid() ) )
			inPlace = false;
		jobs.append( j );
	}

	if ( inPlace ) {
		auto mv = std::make_shared<int>( 0 );
		auto rt = std::make_shared<int>( 0 );
		model->undoStack->beginMacro( tr( "Merge vertices" ) );
		for ( const MergeJob & j : std::as_const( jobs ) ) {
			QModelIndex iShape = model->getBlockIndex( j.sb );
			if ( !model->getIndex( iShape, "Vertex Data" ).isValid() )
				continue;
			const QPersistentModelIndex pShape( iShape );
			const QVector<int> selList = j.selList;
			const bool haveT = j.haveTarget;
			const Vector3 tgt = j.targetLocal;
			auto applyMerge = [this, pShape, selList, mode, threshold, haveT, tgt, mv, rt]() {
				QModelIndex iS( pShape );
				if ( !iS.isValid() )
					return;
				// suppress the per-leaf dataChanged storm (see deleteGeometry)
				model->setState( BaseModel::Processing );
				tlMergeShapeVerts( model, iS, selList, mode, threshold, haveT, tgt, *mv, *rt );
				model->restoreState();
				model->dataChanged( QModelIndex( iS ), QModelIndex( iS ) );
			};
			model->undoStack->push(
				new TlShapeStateCommand( model, iShape, tr( "Merge vertices" ), applyMerge ) );
		}
		model->undoStack->endMacro();
		mergedVerts = *mv;
		removedTris = *rt;
	} else {
		nifSnapshotOp( model, tr( "Merge vertices" ), [&]() {
			// suppress the per-leaf dataChanged storm (see deleteGeometry)
			model->setState( BaseModel::Processing );
			for ( const MergeJob & j : std::as_const( jobs ) )
				tlMergeShapeVerts( model, model->getBlockIndex( j.sb ), j.selList, mode,
					threshold, j.haveTarget, j.targetLocal, mergedVerts, removedTris );
			model->restoreState();
			for ( const MergeJob & j : std::as_const( jobs ) ) {
				QModelIndex iS = model->getBlockIndex( j.sb );
				if ( iS.isValid() )
					model->dataChanged( iS, iS );
			}
		} );
	}

	emit gizmoStatus( tr( "Merged %1 vertices, removed %2 triangles" ).arg( mergedVerts ).arg( removedTris ) );
	pickedElems.clear();
	modelChanged();
	// Redo Panel v2: scrub the merge distance afterwards (the whole merge is
	// one undo macro, so the reapply undoes exactly one entry)
	if ( mode == 2 ) {
		lastMergeDistance = threshold;
		lastOpExRerun = [this]( const QVector<TlOpParam> & ps ) {
			mergeVertices( 2, float( ps.value( 0 ).value ) );
		};
		QVector<TlOpParam> ps( 1 );
		ps[0].label = tr( "Merge Distance" );
		ps[0].type = TlOpParam::Float;
		ps[0].value = threshold;
		ps[0].mn = 0.0;
		ps[0].mx = 1000.0;
		ps[0].step = 0.01;
		ps[0].decimals = 4;
		armOperatorPanelEx( tr( "Merge by Distance" ), ps,
			model->undoStack ? 1 : 0, seed );
	}
}

bool GLView::reapplyOperator( float param )
{
	if ( opReapplying || lastOpKind == 0 )
		return false;
	opReapplying = true;	// suppress re-arming the panel while we re-run
	if ( lastOpKind == 1 ) {
		// merge by distance: undo the previous merge, restore the seed, re-merge
		if ( !model || !model->undoStack || model->undoStack->index() != lastOpUndoIndex ) {
			opReapplying = false;
			return false;	// something else touched the undo stack — stale
		}
		model->undoStack->undo();
		pickedElems = lastOpSeed;
		mergeVertices( 2, param );
		lastOpUndoIndex = model->undoStack ? model->undoStack->index() : -1;
	} else if ( lastOpKind == 2 ) {
		// select linked by angle: restore the seed selection, re-grow
		pickedElems = lastOpSeed;
		selectLinked( true, param );
	} else if ( lastOpKind == 3 ) {
		// Floating decal preview is deliberately in-place: rebuilding cloned
		// blocks and serializing the whole NIF for every scrub tick was very slow.
		if ( !model || !model->undoStack || model->undoStack->index() != lastOpUndoIndex ) {
			opReapplying = false;
			return false;
		}
		QSet<int> touched;
		for ( const DecalPreviewVert & dv : lastDecalVerts ) {
			QModelIndex iShape = model->getBlockIndex( dv.shape );
			if ( !iShape.isValid() ) {
				opReapplying = false;
				return false;
			}
			tlSetVertexLocal( model, iShape, dv.vertex, dv.base + dv.normal * param );
			touched.insert( dv.shape );
		}
		for ( int sb : touched )
			tlUpdateBounds( model, model->getBlockIndex( sb ) );
		modelChanged();
	}
	lastOpParam = param;
	opReapplying = false;
	return true;
}

//! Decimate the selected shapes, with a ratio you can scrub afterwards.
void GLView::decimateSelectedObjects( float ratio )
{
	if ( !model || editMode || objSelection.isEmpty() )
		return;
	QVector<int> shapes;
	for ( int b : objSelection )
		if ( model->blockInherits( model->getBlockIndex( b ), "BSTriShape" ) )
			shapes << b;
	if ( shapes.isEmpty() ) {
		emit gizmoStatus( tr( "Decimate: select one or more BSTriShapes" ) );
		return;
	}

	int before = 0, after = 0, refused = 0;
	// ONE undo step for the whole selection, so scrubbing the ratio afterwards
	// undoes exactly one entry however many shapes were decimated
	const bool changed = nifSnapshotOp( model, tr( "Decimate" ), [&]() {
		for ( const int b : std::as_const( shapes ) ) {
			const QModelIndex iShape = model->getBlockIndex( b );
			before += model->get<int>( iShape, "Num Triangles" );
			if ( !tlSimplifyShapeToRatio( model, iShape, double( ratio ) ) )
				refused++;
			after += model->get<int>( model->getBlockIndex( b ), "Num Triangles" );
			tlUpdateBounds( model, model->getBlockIndex( b ) );
		}
	} );
	// a shape the simplifier would not load is worth saying out loud rather than
	// reporting as "decimated, 224 triangles to 224"
	if ( refused )
		emit gizmoStatus( tr( "Decimate: %1 of %2 shape(s) had no geometry the simplifier could load" )
			.arg( refused ).arg( shapes.size() ) );
	if ( !changed ) {
		emit gizmoStatus( tr( "Decimate: nothing was changed" ) );
		return;
	}
	modelChanged();

	lastOpExRerun = [this]( const QVector<TlOpParam> & ps ) {
		decimateSelectedObjects( float( ps.value( 0 ).value ) );
	};
	QVector<TlOpParam> ps( 1 );
	ps[0].label = tr( "Ratio" );
	ps[0].type = TlOpParam::Float;
	ps[0].value = double( ratio );
	ps[0].mn = 0.001;
	ps[0].mx = 1.0;
	ps[0].step = 0.01;
	ps[0].decimals = 3;
	armOperatorPanelEx( tr( "Decimate" ), ps, model->undoStack ? 1 : 0, QVector<PickedElement>() );

	emit gizmoStatus( tr( "Decimated %1 shape(s): %2 triangles to %3" )
		.arg( shapes.size() ).arg( before ).arg( after ) );
}

void GLView::commitOperatorPreview()
{
	if ( lastOpKind != 3 || !model || !model->undoStack
		|| model->undoStack->index() != lastOpUndoIndex || lastOpUndoIndex <= 0 )
		return;
	QByteArray after;
	QBuffer buf( &after );
	if ( !buf.open( QIODevice::WriteOnly ) || !model->save( buf ) )
		return;
	const QUndoCommand * command = model->undoStack->command( lastOpUndoIndex - 1 );
	auto snapshot = dynamic_cast<NifSnapshotCommand *>( const_cast<QUndoCommand *>( command ) );
	if ( snapshot )
		snapshot->setAfterSnapshot( after );
}

// ---------------------------------------------------------------------------
// generalized operator redo panel (Redo Panel v2, MODELING_TOOLS_PLAN F0.a)

void GLView::armOperatorPanelEx( const QString & title, const QVector<TlOpParam> & params,
	int undoSteps, const QVector<PickedElement> & seed )
{
	if ( opExReapplying )
		return;
	lastOpExParams = params;
	lastOpExUndoSteps = std::max( undoSteps, 0 );
	lastOpExSeed = seed;
	lastOpExUndoIndex = ( model && model->undoStack ) ? model->undoStack->index() : -1;
	emit operatorPanelEx( title, params );
}

bool GLView::reapplyOperatorEx( const QVector<TlOpParam> & params )
{
	if ( opExReapplying || !lastOpExRerun || !model || !model->undoStack )
		return false;
	if ( model->undoStack->index() != lastOpExUndoIndex )
		return false;	// something else touched the undo stack — stale
	opExReapplying = true;
	for ( int i = 0; i < lastOpExUndoSteps; i++ )
		model->undoStack->undo();
	pickedElems = lastOpExSeed;	// re-run on the operator's original selection
	const int base = model->undoStack->index();
	lastOpExRerun( params );
	lastOpExUndoSteps = model->undoStack->index() - base;
	lastOpExUndoIndex = model->undoStack->index();
	lastOpExParams = params;
	opExReapplying = false;
	update();
	return true;
}

//! FO4 skin instance behind a shape (the "Skin" link → BSSkin::Instance).
static QModelIndex joinSkinInstance( NifModel * m, const QModelIndex & iShape )
{
	QModelIndex iInst = m->getBlockIndex( m->getLink( iShape, "Skin" ) );
	return m->isNiBlock( iInst, "BSSkin::Instance" ) ? iInst : QModelIndex();
}

//! BSSkin::BoneData behind a skin instance (its "Data" link).
static QModelIndex joinBoneData( NifModel * m, const QModelIndex & iInst )
{
	QModelIndex iData = m->getBlockIndex( m->getLink( iInst, "Data" ) );
	return m->isNiBlock( iData, "BSSkin::BoneData" ) ? iData : QModelIndex();
}

//! Union a source shape's skin bones into the active's BSSkin::Instance + BoneData.
static bool joinMergeBones( NifModel * m, const QModelIndex & iActiveInst,
	const QModelIndex & iActiveData, const QModelIndex & iSrcInst,
	const QModelIndex & iSrcData, QHash<int, int> & boneMap )
{
	QModelIndex iAB = m->getIndex( iActiveInst, "Bones" );
	QModelIndex iAL = m->getIndex( iActiveData, "Bone List" );
	QModelIndex iSB = m->getIndex( iSrcInst, "Bones" );
	QModelIndex iSL = m->getIndex( iSrcData, "Bone List" );
	if ( !iAB.isValid() || !iAL.isValid() || !iSB.isValid() || !iSL.isValid() )
		return false;

	const int aCount = m->rowCount( iAB );
	const int sCount = m->rowCount( iSB );
	QVector<int> activeNodes( aCount );
	for ( int i = 0; i < aCount; i++ )
		activeNodes[i] = m->getLink( m->getIndex( iAB, i ) );

	QVector<int> appendSrc;	// source bone rows the active does not already have
	for ( int j = 0; j < sCount; j++ ) {
		int node = m->getLink( m->getIndex( iSB, j ) );
		int at = activeNodes.indexOf( node );
		if ( at < 0 ) {
			at = aCount + appendSrc.size();
			appendSrc.append( j );
			activeNodes.append( node );
		}
		boneMap.insert( j, at );
	}
	const int newCount = aCount + appendSrc.size();
	if ( newCount > 256 )
		return false;
	if ( appendSrc.isEmpty() )
		return true;

	m->set<quint32>( iActiveInst, "Num Bones", quint32( newCount ) );
	m->updateArraySize( iAB );
	m->set<quint32>( iActiveData, "Num Bones", quint32( newCount ) );
	m->updateArraySize( iAL );
	for ( int n = 0; n < appendSrc.size(); n++ ) {
		int ai = aCount + n, sj = appendSrc[n];
		m->setLink( m->getIndex( iAB, ai ), m->getLink( m->getIndex( iSB, sj ) ) );
		tlCopyItemValues( m, m->getIndex( iSL, sj ), m->getIndex( iAL, ai ) );	// sphere+rot+trans+scale
	}
	return true;
}

//! Remap the per-vertex Bone Indices of a just-appended vertex range through a
//! source→active bone map (indices came across pointing into the source's list).
static void joinRemapBoneIndices( NifModel * m, const QModelIndex & iShape,
	int firstVert, int count, const QHash<int, int> & boneMap )
{
	QModelIndex iVD = m->getIndex( iShape, "Vertex Data" );
	for ( int i = firstVert; i < firstVert + count; i++ ) {
		QModelIndex iIdx = m->getIndex( m->getIndex( iVD, i ), "Bone Indices" );
		if ( !iIdx.isValid() || m->rowCount( iIdx ) != 4 )
			continue;
		for ( int k = 0; k < 4; k++ ) {
			int old = m->get<quint8>( m->getIndex( iIdx, k ) );
			m->set<quint8>( m->getIndex( iIdx, k ), quint8( boneMap.value( old, 0 ) ) );
		}
	}
}

//! Merge FO4 sub-index segments after a Join.
static void joinMergeSegmentsByIndex( NifModel * m, const QModelIndex & iActive,
	const QVector<QPair<int, int>> & donors, bool & droppedSubsegs )
{
	if ( !m->blockInherits( iActive, "BSSubIndexTriShape" ) )
		return;

	QModelIndex iTris = m->getIndex( iActive, "Triangles" );
	const int nTris = m->rowCount( iTris );
	QVector<Triangle> tris( nTris );
	for ( int t = 0; t < nTris; t++ )
		tris[t] = m->get<Triangle>( m->getIndex( iTris, t ) );

	struct Sub { int start, num; quint32 parent, unused; };	// triangle units
	struct Seg { int start, num; quint32 parentArr; QVector<Sub> subs; };

	// the active's segments (with subsegments)
	QVector<Seg> recv;
	QModelIndex iActSeg = m->getIndex( iActive, "Segment" );
	const int recvNum = m->rowCount( iActSeg );
	for ( int i = 0; i < recvNum; i++ ) {
		QModelIndex s = m->getIndex( iActSeg, i );
		Seg seg;
		seg.start = int( m->get<quint32>( s, "Start Index" ) ) / 3;
		seg.num = int( m->get<quint32>( s, "Num Primitives" ) );
		seg.parentArr = m->get<quint32>( s, "Parent Array Index" );
		QModelIndex iSub = m->getIndex( s, "Sub Segment" );
		for ( int j = 0; j < m->rowCount( iSub ); j++ ) {
			QModelIndex ss = m->getIndex( iSub, j );
			seg.subs.append( { int( m->get<quint32>( ss, "Start Index" ) ) / 3,
			                   int( m->get<quint32>( ss, "Num Primitives" ) ),
			                   m->get<quint32>( ss, "Parent Array Index" ),
			                   m->get<quint32>( ss, "Unused" ) } );
		}
		recv.append( seg );
	}

	// each donor's segments, in MERGED-buffer triangle coordinates
	QVector<QVector<QPair<int, int>>> don;	// per donor: per slot (start, num)
	for ( const auto & d : donors ) {
		QModelIndex iD = m->getBlockIndex( d.first );
		const int base = d.second;
		QVector<QPair<int, int>> segs;
		if ( m->blockInherits( iD, "BSSubIndexTriShape" ) && m->get<quint32>( iD, "Num Segments" ) > 0 ) {
			if ( m->get<quint32>( iD, "Num Segments" ) < m->get<quint32>( iD, "Total Segments" ) )
				droppedSubsegs = true;
			QModelIndex iDSeg = m->getIndex( iD, "Segment" );
			for ( int i = 0; i < m->rowCount( iDSeg ); i++ ) {
				QModelIndex s = m->getIndex( iDSeg, i );
				segs.append( { base + int( m->get<quint32>( s, "Start Index" ) ) / 3,
				               int( m->get<quint32>( s, "Num Primitives" ) ) } );
			}
		} else {
			segs.append( { base, m->get<int>( iD, "Num Triangles" ) } );	// unsegmented -> slot 0
		}
		don.append( segs );
	}

	int maxIdx = recvNum;
	for ( const auto & ds : don )
		maxIdx = qMax( maxIdx, ds.size() );

	// rebuild the triangle order grouped by slot: receiver slot i, then each
	// donor's slot i
	QVector<Triangle> out;
	out.reserve( nTris );
	QVector<Seg> outSeg;
	QVector<bool> used( nTris, false );
	for ( int i = 0; i < maxIdx; i++ ) {
		Seg os; os.start = out.size(); os.parentArr = 0xFFFFFFFFu;
		if ( i < recv.size() ) {
			const Seg & rs = recv[i];
			int b = out.size();
			for ( int t = 0; t < rs.num && rs.start + t < nTris; t++ ) {
				out.append( tris[rs.start + t] );
				used[rs.start + t] = true;
			}
			os.parentArr = rs.parentArr;
			for ( const Sub & su : rs.subs )
				os.subs.append( { b + ( su.start - rs.start ), su.num, su.parent, su.unused } );
		}
		for ( const auto & ds : don )
			if ( i < ds.size() )
				for ( int t = 0; t < ds[i].second && ds[i].first + t < nTris; t++ ) {
					out.append( tris[ds[i].first + t] );
					used[ds[i].first + t] = true;
				}
		os.num = out.size() - os.start;
		outSeg.append( os );
	}
	// safety: any triangle no segment claimed goes into the last slot so nothing
	// is dropped (well-formed FO4 meshes cover everything, so this is usually a no-op)
	if ( out.size() < nTris ) {
		if ( outSeg.isEmpty() )
			outSeg.append( { 0, 0, 0xFFFFFFFFu, {} } );
		for ( int t = 0; t < nTris; t++ )
			if ( !used[t] ) { out.append( tris[t] ); outSeg.last().num++; }
	}

	// write the reordered triangles
	for ( int t = 0; t < out.size() && t < nTris; t++ )
		m->set<Triangle>( m->getIndex( iTris, t ), out[t] );

	// write Segment[] (slot count only grows if a donor had more slots)
	int totalSubs = 0;
	for ( const Seg & o : outSeg )
		totalSubs += o.subs.size();
	m->set<quint32>( iActive, "Num Segments", quint32( outSeg.size() ) );
	m->set<quint32>( iActive, "Total Segments", quint32( outSeg.size() + totalSubs ) );
	iActSeg = m->getIndex( iActive, "Segment" );
	m->updateArraySize( iActSeg );
	for ( int i = 0; i < outSeg.size(); i++ ) {
		QModelIndex s = m->getIndex( iActSeg, i );
		m->set<quint32>( s, "Start Index", quint32( outSeg[i].start * 3 ) );
		m->set<quint32>( s, "Num Primitives", quint32( outSeg[i].num ) );
		m->set<quint32>( s, "Parent Array Index", outSeg[i].parentArr );
		m->set<quint32>( s, "Num Sub Segments", quint32( outSeg[i].subs.size() ) );
		QModelIndex iSub = m->getIndex( s, "Sub Segment" );
		m->updateArraySize( iSub );
		for ( int j = 0; j < outSeg[i].subs.size(); j++ ) {
			QModelIndex ss = m->getIndex( iSub, j );
			m->set<quint32>( ss, "Start Index", quint32( outSeg[i].subs[j].start * 3 ) );
			m->set<quint32>( ss, "Num Primitives", quint32( outSeg[i].subs[j].num ) );
			m->set<quint32>( ss, "Parent Array Index", outSeg[i].subs[j].parent );
			m->set<quint32>( ss, "Unused", outSeg[i].subs[j].unused );
		}
	}
	m->set<quint32>( iActive, "Num Primitives", quint32( nTris ) );

	// Shared Segment Data: the active's Per-Segment-Data / Segment Starts / SSF stay valid as-is when the slot
	// count is unchanged (the common case — donor slots fit within the active's).
	QModelIndex iSD = m->getIndex( iActive, "Segment Data" );
	if ( iSD.isValid() && outSeg.size() > recvNum ) {
		int oldNum = m->get<quint32>( iSD, "Num Segments" );
		int oldTot = m->get<quint32>( iSD, "Total Segments" );
		m->set<quint32>( iSD, "Num Segments", quint32( outSeg.size() ) );
		m->set<quint32>( iSD, "Total Segments", quint32( outSeg.size() + totalSubs ) );
		QModelIndex iStarts = m->getIndex( iSD, "Segment Starts" );
		m->updateArraySize( iStarts );
		QModelIndex iPsd = m->getIndex( iSD, "Per Segment Data" );
		m->updateArraySize( iPsd );
		for ( int i = oldNum; i < outSeg.size(); i++ ) {
			m->set<quint32>( m->getIndex( iStarts, i ), quint32( oldTot + ( i - oldNum ) ) );
			QModelIndex p = m->getIndex( iPsd, oldTot + ( i - oldNum ) );
			m->set<quint32>( p, "User Index", quint32( i ) );
			m->set<quint32>( p, "Bone ID", 0xFFFFFFFFu );
			m->set<quint32>( p, "Num Cut Offsets", 0 );
		}
	}
}

void GLView::joinSelectedObjects()
{
	joinObjects( objActive, objSelection );
}

//! Join \a selection into \a active, which must be a BSTriShape.
void GLView::joinObjects( int active, QSet<int> selection )
{
	if ( !model || editMode || active < 0 || selection.size() < 2 )
		return;
	QModelIndex iActive = model->getBlockIndex( active );
	if ( !model->blockInherits( iActive, "BSTriShape" ) ) {
		emit gizmoStatus( tr( "Join: the active object must be a BSTriShape" ) );
		return;
	}
	quint64 activeDesc = model->get<BSVertexDesc>( iActive, "Vertex Desc" ).Value();
	const quint16 activeFlags = quint16( ( activeDesc >> 44 ) & 0xFFFF );
	// attributes we can synthesise a sensible default for on a source that lacks
	// them (opaque-white color, single-bone bind, zero eye data); everything else
	// (position precision, UVs, normals, tangents) must match to merge by field.
	const quint16 fillable = quint16( VF_COLORS | VF_SKINNED | VF_EYEDATA );

	// compatible sources: same structural vertex format as the active, and no attribute the active lacks.
	QVector<QPair<int, quint16>> sources;	// (block, fillMask)
	bool richerSkipped = false;
	for ( int sb : selection ) {
		if ( sb == active )
			continue;
		QModelIndex iS = model->getBlockIndex( sb );
		if ( !model->blockInherits( iS, "BSTriShape" ) )
			continue;
		quint16 srcFlags = quint16( ( model->get<BSVertexDesc>( iS, "Vertex Desc" ).Value() >> 44 ) & 0xFFFF );
		if ( ( activeFlags & ~fillable ) != ( srcFlags & ~fillable ) )
			continue;	// different structural layout — cannot merge by field
		if ( srcFlags & ~activeFlags ) {	// source has an attribute the active lacks
			richerSkipped = true;
			continue;
		}
		sources.append( { sb, quint16( activeFlags & ~srcFlags & fillable ) } );
	}
	if ( sources.isEmpty() ) {
		emit gizmoStatus( richerSkipped
			? tr( "Join: selected mesh(es) have vertex data the active lacks — make the "
				"richest mesh (e.g. the one with vertex colors) the active object" )
			: tr( "Join: no compatible meshes selected (need a matching vertex format)" ) );
		return;
	}

	// rigging-aware merge: the active's skin (BSSkin::Instance + BoneData) is
	// extended with each source's bones and every appended vertex's Bone Indices
	// is remapped into the merged bone list; FO4 segments are concatenated.
	QPersistentModelIndex pActiveInst = joinSkinInstance( model, iActive );
	QPersistentModelIndex pActiveData =
		pActiveInst.isValid() ? joinBoneData( model, QModelIndex( pActiveInst ) ) : QModelIndex();
	const bool activeSkinned = pActiveInst.isValid() && pActiveData.isValid();
	const bool activeSegmented = model->blockInherits( iActive, "BSSubIndexTriShape" );

	Transform activeWorld;
	if ( Node * an = scene->getNode( model, iActive ) )
		activeWorld = an->worldTrans();

	int joined = 0;
	bool capSkipped = false, boneCapSkipped = false, droppedSubsegs = false;
	QVector<int> merged;
	QPersistentModelIndex pActive( iActive );
	// DELIBERATELY snapshot undo (the one remaining topology op with a reload flash on Ctrl+Z): Join REMOVES
	// the source blocks, which renumbers every block above them and rewrites links model-wide — restoring that
	// in place would need exact block re-insertion at original indices with full link mending.
	nifSnapshotOp( model, tr( "Join geometry" ), [&]() {
		Transform activeInv = activeWorld.inverted();
		// suppress per-write signals during the bulk append: otherwise every live
		// view reacts to each of thousands of vertex writes — quadratic, a
		// multi-second freeze on high-poly joins (mirrors the other topology ops)
		model->setState( BaseModel::Processing );

		// donors whose segments get appended to the active after the merge:
		// (source block number, its triangle base in the merged mesh)
		QVector<QPair<int, int>> segDonors;

		for ( const QPair<int, quint16> & src : sources ) {
			const int sb = src.first;
			const quint16 fillMask = src.second;
			QModelIndex iA( pActive );
			QModelIndex iS = model->getBlockIndex( sb );
			int oldNV = model->get<int>( iA, "Num Vertices" );
			int oldNT = model->get<int>( iA, "Num Triangles" );
			int addNV = model->get<int>( iS, "Num Vertices" );
			int addNT = model->get<int>( iS, "Num Triangles" );
			if ( addNV <= 0 || addNT <= 0 )
				continue;
			// vertex indices and Num Vertices are uint16 — merging past the
			// cap wraps the reindexed triangles onto unrelated vertices
			if ( oldNV + addNV > 0xFFFF ) {
				capSkipped = true;
				continue;
			}

			// union the source's bones into the active skin FIRST (so a 256-bone
			// overflow skips the source before any geometry is appended)
			QHash<int, int> boneMap;
			QModelIndex iSInst, iSData;
			if ( activeSkinned ) {
				iSInst = joinSkinInstance( model, iS );
				iSData = iSInst.isValid() ? joinBoneData( model, iSInst ) : QModelIndex();
				if ( iSInst.isValid() && iSData.isValid()
					&& !joinMergeBones( model, QModelIndex( pActiveInst ), QModelIndex( pActiveData ),
						iSInst, iSData, boneMap ) ) {
					boneCapSkipped = true;
					continue;
				}
			}

			Transform srcWorld;
			if ( Node * sn = scene->getNode( model, iS ) )
				srcWorld = sn->worldTrans();
			Transform relT = activeInv * srcWorld;
			bool ident = tlNearIdentity( relT );

			int dataSize = model->get<int>( iA, "Data Size" );
			int stride = ( oldNV > 0 ) ? ( dataSize - oldNT * 6 ) / oldNV : 0;

			// append vertex data (verbatim — colors/weights carry over — then
			// transform position/normal/tangent into the active's space)
			model->set<int>( iA, "Num Vertices", oldNV + addNV );
			QModelIndex iAVD = model->getIndex( iA, "Vertex Data" );
			QModelIndex iSVD = model->getIndex( iS, "Vertex Data" );
			model->updateArraySize( iAVD );
			for ( int i = 0; i < addNV; i++ ) {
				QModelIndex sVert = model->getIndex( iSVD, i );
				QModelIndex dVert = model->getIndex( iAVD, oldNV + i );
				// A freshly grown BSVertexData row leaves its #ARG#-conditional arrays (Bone Weights/Indices)
				// 0-length until a deferred cascade, so tlCopyItemValues would silently drop the skin.
				for ( const char * fld : { "Bone Weights", "Bone Indices" } ) {
					QModelIndex da = model->getIndex( dVert, fld );
					QModelIndex sa = model->getIndex( sVert, fld );
					if ( da.isValid() && sa.isValid() && model->rowCount( da ) < model->rowCount( sa ) )
						model->updateArraySize( da );
				}
				tlCopyItemValues( model, sVert, dVert );
				if ( !ident ) {
					Vector3 v = model->get<Vector3>( dVert, "Vertex" );
					tlSetVertexLocal( model, iA, oldNV + i, relT * v );
					if ( model->getIndex( dVert, "Normal" ).isValid() ) {
						Vector3 n = relT.rotation * model->get<Vector3>( dVert, "Normal" );
						n.normalize();
						model->set<ByteVector3>( dVert, "Normal", n );
					}
					if ( model->getIndex( dVert, "Tangent" ).isValid() ) {
						Vector3 tg = relT.rotation * model->get<Vector3>( dVert, "Tangent" );
						tg.normalize();
						model->set<ByteVector3>( dVert, "Tangent", tg );
					}
				}
				// promote a source vertex to the active's superset: default any
				// attribute the active has but the source lacked
				if ( fillMask & VF_COLORS )
					model->set<ByteColor4>( dVert, "Vertex Colors", ByteColor4( FloatVector4( 1.0f ) ) );	// opaque white
				if ( fillMask & VF_SKINNED ) {
					QModelIndex iW = model->getIndex( dVert, "Bone Weights" );
					QModelIndex iI = model->getIndex( dVert, "Bone Indices" );
					if ( iW.isValid() && iI.isValid() )
						for ( int j = 0; j < 4; j++ ) {
							model->set<float>( model->getIndex( iW, j ), j == 0 ? 1.0f : 0.0f );
							model->set<quint8>( model->getIndex( iI, j ), 0 );
						}
				}
				if ( ( fillMask & VF_EYEDATA ) && model->getIndex( dVert, "Eye Data" ).isValid() )
					model->set<float>( dVert, "Eye Data", 0.0f );
			}
			// remap the appended verts' Bone Indices into the merged bone list
			if ( activeSkinned && !boneMap.isEmpty() )
				joinRemapBoneIndices( model, iA, oldNV, addNV, boneMap );

			// append triangles, reindexed by the vertex offset
			QModelIndex iAT = model->getIndex( iA, "Triangles" );
			QModelIndex iST = model->getIndex( iS, "Triangles" );
			model->set<int>( iA, "Num Triangles", oldNT + addNT );
			model->updateArraySize( iAT );
			for ( int t = 0; t < addNT; t++ ) {
				Triangle tri = model->get<Triangle>( model->getIndex( iST, t ) );
				tri[0] = quint16( tri[0] + oldNV );
				tri[1] = quint16( tri[1] + oldNV );
				tri[2] = quint16( tri[2] + oldNV );
				model->set<Triangle>( model->getIndex( iAT, oldNT + t ), tri );
			}
			if ( stride > 0 )
				model->set<int>( iA, "Data Size", ( oldNV + addNV ) * stride + ( oldNT + addNT ) * 6 );

			// remember this donor + its triangle base so its segments can be
			// appended to the active's segmentation after the merge
			if ( activeSegmented )
				segDonors.append( { sb, oldNT } );

			joined++;
			merged.append( sb );
		}

		// merge each donor's segments into the active's matching slots (reorders
		// triangles), keeping the active's subsegments / shared Segment Data intact
		if ( activeSegmented && joined > 0 )
			joinMergeSegmentsByIndex( model, QModelIndex( pActive ), segDonors, droppedSubsegs );

		// end of bulk writes: restore normal signalling, emit one change for the
		// whole active block, then do the few-op bounds + block removal live
		model->restoreState();
		model->dataChanged( QModelIndex( pActive ), QModelIndex( pActive ) );

		tlUpdateBounds( model, QModelIndex( pActive ) );

		// remove ONLY the merged source blocks (high -> low so numbers stay
		// valid); skipped sources must survive untouched
		QVector<int> rm = merged;
		std::sort( rm.begin(), rm.end(), std::greater<int>() );
		for ( int sb : rm )
			model->removeNiBlock( sb );
	} );

	if ( joined == 0 ) {
		emit gizmoStatus( capSkipped
			? tr( "Join: would exceed the 65,535-vertex limit of BSTriShape" )
			: boneCapSkipped
				? tr( "Join: would exceed the 256-bone limit of BSSkin" )
				: tr( "Join: nothing merged" ) );
		return;
	}

	int newActive = model->getBlockNumber( QModelIndex( pActive ) );
	objSelection.clear();
	objActive = newActive;
	if ( newActive >= 0 ) {
		objSelection.insert( newActive );
		scene->currentBlock = model->getBlockIndex( newActive );
		scene->currentIndex = QModelIndex( scene->currentBlock );
	}
	emit objectSelectionChanged();
	emit gizmoStatus( tr( "Joined %1 mesh(es) into the active object" ).arg( joined )
		+ ( capSkipped ? tr( " (some skipped at the 65,535-vertex limit)" ) : QString() )
		+ ( boneCapSkipped ? tr( " (some skipped at the 256-bone limit)" ) : QString() )
		+ ( richerSkipped ? tr( " (some skipped — richer vertex format than the active)" ) : QString() )
		+ ( droppedSubsegs ? tr( " (donor subsegments not carried)" ) : QString() ) );
	modelChanged();
}

void GLView::deleteSelectedObjects( bool confirm )
{
	if ( !model || editMode || objSelection.isEmpty() )
		return;
	deleteBlocks( QVector<int>( objSelection.constBegin(), objSelection.constEnd() ), confirm );
}

int GLView::deleteBlocks( const QVector<int> & blocks, bool confirm )
{
	if ( !model )
		return 0;
	// keep only valid, distinct blocks
	QSet<int> roots;
	for ( int b : blocks )
		if ( b >= 0 && b < model->getBlockCount() )
			roots.insert( b );
	if ( roots.isEmpty() )
		return 0;

	// ASKING IS THE X KEY'S JOB, not this function's:
	// Blender splits the two: X puts up "Delete selected objects?" and Delete just deletes.
	if ( confirm ) {
		QMessageBox box( QMessageBox::NoIcon, tr( "Delete" ),
			tr( "Delete selected objects?" ), QMessageBox::NoButton );
		QPushButton * del = box.addButton( tr( "Delete" ), QMessageBox::AcceptRole );
		box.addButton( tr( "Cancel" ), QMessageBox::RejectRole );
		box.setDefaultButton( del );
		// Blender-style: frameless and skin-coloured, with Delete in the selection
		// blue and under the pointer, not a titled system dialog mid-screen
		tlStyleConfirmPopup( &box, del );
		tlPlacePopupAtCursor( &box, del );
		box.exec();
		if ( box.clickedButton() != del )
			return 0;
	}

	// branch closure: each selected block plus every descendant it parents
	// (matches Remove Branch; shared refs / property blocks are left alone)
	QSet<int> closure;
	std::function<void( int )> collect = [&]( int b ) {
		if ( b < 0 || closure.contains( b ) )
			return;
		closure.insert( b );
		for ( int link : model->getChildLinks( b ) )
			if ( link >= 0 && model->getParent( link ) == b )
				collect( link );
	};
	for ( int b : std::as_const( roots ) )
		collect( b );

	// parents that survive the deletion get a dangling -1 child link to prune
	QSet<int> survivingParents;
	for ( int b : std::as_const( roots ) ) {
		int p = model->getParent( b );
		if ( p >= 0 && !closure.contains( p ) )
			survivingParents.insert( p );
	}

	// block numbers shift as rows are removed; track everything by persistent
	// index so the whole thing is order-independent and one undo step
	QVector<QPersistentModelIndex> pDelete;
	for ( int b : std::as_const( closure ) )
		pDelete.append( model->getBlockIndex( b ) );
	QVector<QPersistentModelIndex> pParents;
	for ( int p : std::as_const( survivingParents ) )
		pParents.append( model->getBlockIndex( p ) );

	// block removal renumbers every later block and rewrites links model-wide;
	// a whole-model snapshot is the safe single-step undo (as Join uses)
	nifSnapshotOp( model, tr( "Delete objects" ), [&]() {
		for ( const QPersistentModelIndex & p : std::as_const( pDelete ) )
			if ( p.isValid() )
				model->removeNiBlock( model->getBlockNumber( p ) );
		for ( const QPersistentModelIndex & p : std::as_const( pParents ) )
			if ( p.isValid() )
				while ( tlRemoveNullChildLink( model, model->getBlockNumber( p ) ) )
					;
	} );

	// the selection is gone; drop any stale references and refresh
	objSelection.clear();
	objActive = -1;
	pickedElems.clear();
	scene->currentBlock = QModelIndex();
	scene->currentIndex = QModelIndex();
	emit objectSelectionChanged();
	emit gizmoStatus( tr( "Deleted %1 object(s)" ).arg( roots.size() ) );
	modelChanged();
	return roots.size();
}

void GLView::duplicateElements()
{
	if ( !model || pickedElems.isEmpty() )
		return;

	auto edgeKey = []( int a, int b ) {
		return ( quint64( std::min( a, b ) ) << 32 ) | quint64( std::max( a, b ) );
	};
	Q_UNUSED( edgeKey );

	QHash<int, QSet<int>> selVerts = pickedVertexRefs();
	QHash<int, QSet<int>> selFacesX;
	for ( const auto & pe : pickedElems )
		if ( pe.type == 3 && pe.shapeBlock >= 0 )
			selFacesX[pe.shapeBlock].insert( pe.e0 );

	QSet<int> shapeSet;
	for ( int k : selVerts.keys() )
		shapeSet.insert( k );
	for ( int k : selFacesX.keys() )
		shapeSet.insert( k );
	if ( shapeSet.isEmpty() )
		return;

	QVector<PickedElement> newSel;
	int totalV = 0;
	bool capSkipped = false;
	auto lastNewShape = std::make_shared<int>( -1 );
	int newShapeCount = 0;

	// per-shape inputs precomputed from pre-op state so the redo closures are
	// deterministic; the append-only mutation runs under an in-place command
	const bool macroU = ( model->undoStack != nullptr );
	if ( macroU )
		model->undoStack->beginMacro( tr( "Duplicate" ) );
	for ( int sb : shapeSet ) {
		QModelIndex iShape = model->getBlockIndex( sb );
		if ( !model->blockInherits( iShape, "BSTriShape" ) )
			continue;
		QModelIndex iVD = model->getIndex( iShape, "Vertex Data" );
		QModelIndex iTris = model->getIndex( iShape, "Triangles" );
		if ( !iVD.isValid() || !iTris.isValid() )
			continue;
		const int oldNV = model->get<int>( iShape, "Num Vertices" );
		const int oldNT = model->get<int>( iShape, "Num Triangles" );

		const QSet<int> & sv = selVerts.value( sb );
		const QSet<int> & sfx = selFacesX.value( sb );

		// faces to duplicate: explicit face selection or all-verts-selected
		QVector<int> dupFaces;
		for ( int t = 0; t < oldNT; t++ ) {
			Triangle tri = model->get<Triangle>( model->getIndex( iTris, t ) );
			bool dup = sfx.contains( t )
				|| ( !sv.isEmpty() && sv.contains( tri[0] ) && sv.contains( tri[1] ) && sv.contains( tri[2] ) );
			if ( dup )
				dupFaces.append( t );
		}

		// verts to duplicate = selected verts + verts of the duplicated faces
		QSet<int> dupVertsSet = sv;
		for ( int t : dupFaces ) {
			Triangle tri = model->get<Triangle>( model->getIndex( iTris, t ) );
			dupVertsSet.insert( tri[0] );
			dupVertsSet.insert( tri[1] );
			dupVertsSet.insert( tri[2] );
		}
		if ( dupVertsSet.isEmpty() )
			continue;
		// vertex indices and Num Vertices are uint16 — a duplicate past the cap wraps every new Triangle write
		// onto unrelated early vertices.
		if ( oldNV + dupVertsSet.size() > 0xFFFF ) {
			if ( dupFaces.isEmpty() ) {
				capSkipped = true;	// loose verts only: no faces to carry over
				continue;
			}
			const QString srcName = model->get<QString>( iShape, "Name" );
			QMessageBox capBox( QMessageBox::NoIcon, tr( "Duplicate" ),
				tr( "Duplicating %1 vertices would push \"%2\" past the "
					"65,535-vertex limit of one BSTriShape.\n\n"
					"Duplicate the selection into a NEW shape instead?" )
					.arg( dupVertsSet.size() ).arg( srcName ), QMessageBox::NoButton );
			QPushButton * newShapeBtn = capBox.addButton( tr( "New Shape" ), QMessageBox::AcceptRole );
			capBox.addButton( tr( "Cancel" ), QMessageBox::RejectRole );
			capBox.setDefaultButton( newShapeBtn );
			// the same look as the delete confirmation: these are the pair a user
			// meets, and one dressed as a system dialog would stand out
			tlStyleConfirmPopup( &capBox, newShapeBtn );
			tlPlacePopupAtCursor( &capBox, newShapeBtn );
			capBox.exec();
			if ( capBox.clickedButton() != newShapeBtn ) {
				capSkipped = true;
				continue;
			}
			QVector<bool> dupMask( oldNT, false );
			for ( int t : std::as_const( dupFaces ) )
				dupMask[t] = true;
			auto parents = std::make_shared<QVector<int>>();
			auto applyDupNew = [this, sb, dupMask, parents, lastNewShape]() {
				int nNew = tlCloneShapeWithProps( model, sb );
				if ( nNew < 0 )
					return;
				int parentNum = model->getParent( sb );
				if ( parentNum >= 0 ) {
					blockLink( model, model->getBlockIndex( parentNum ), model->getBlockIndex( nNew ) );
					parents->append( parentNum );
				}
				QString nm = model->get<QString>( model->getBlockIndex( sb ), "Name" );
				model->set<QString>( model->getBlockIndex( nNew ), "Name", tlUniqueNodeName( model, nm ) );
				tlKeepTriangles( model, model->getBlockIndex( nNew ),
					[dupMask]( int t ) { return t >= 0 && t < dupMask.size() && dupMask.at( t ); } );
				*lastNewShape = nNew;
			};
			if ( model->undoStack )
				model->undoStack->push( new TlBlockAppendCommand( model,
					tr( "Duplicate" ), applyDupNew, parents ) );
			else
				applyDupNew();
			newShapeCount++;
			continue;
		}

		QVector<int> dupVerts( dupVertsSet.constBegin(), dupVertsSet.constEnd() );
		std::sort( dupVerts.begin(), dupVerts.end() );
		QHash<int, int> vremap;
		for ( int i = 0; i < dupVerts.size(); i++ )
			vremap.insert( dupVerts[i], oldNV + i );
		QHash<int, int> fremap;
		for ( int i = 0; i < dupFaces.size(); i++ )
			fremap.insert( dupFaces[i], oldNT + i );

		const QPersistentModelIndex pShape( iShape );
		auto applyDup = [this, pShape, dupVerts, dupFaces, vremap, oldNV, oldNT]() {
			QModelIndex iS( pShape );
			if ( !iS.isValid() )
				return;
			// suppress the per-leaf dataChanged storm (see deleteGeometry)
			model->setState( BaseModel::Processing );
			QModelIndex iVD2 = model->getIndex( iS, "Vertex Data" );
			QModelIndex iT2 = model->getIndex( iS, "Triangles" );
			const int ds = model->get<int>( iS, "Data Size" );
			const int stride = ( oldNV > 0 ) ? ( ds - oldNT * 6 ) / oldNV : 0;

			// append the duplicated verts (verbatim - same positions/normals)
			const int addNV = dupVerts.size();
			model->set<int>( iS, "Num Vertices", oldNV + addNV );
			model->updateArraySize( iVD2 );
			for ( int i = 0; i < addNV; i++ )
				tlCopyItemValues( model, model->getIndex( iVD2, dupVerts[i] ), model->getIndex( iVD2, oldNV + i ) );

			// append the duplicated faces (reindexed to the new verts)
			const int addNT = dupFaces.size();
			if ( addNT > 0 ) {
				model->set<int>( iS, "Num Triangles", oldNT + addNT );
				model->updateArraySize( iT2 );
				for ( int i = 0; i < addNT; i++ ) {
					Triangle tri = model->get<Triangle>( model->getIndex( iT2, dupFaces[i] ) );
					tri[0] = quint16( vremap.value( tri[0] ) );
					tri[1] = quint16( vremap.value( tri[1] ) );
					tri[2] = quint16( vremap.value( tri[2] ) );
					model->set<Triangle>( model->getIndex( iT2, oldNT + i ), tri );
				}
			}
			if ( stride > 0 )
				model->set<int>( iS, "Data Size", ( oldNV + addNV ) * stride + ( oldNT + addNT ) * 6 );
			model->restoreState();
			model->dataChanged( QModelIndex( iS ), QModelIndex( iS ) );
		};
		if ( model->undoStack )
			model->undoStack->push( new TlShapeStateCommand( model, iShape, tr( "Duplicate" ), applyDup ) );
		else
			applyDup();

		// mirror the selection onto the duplicate (coincident, so the world
		// positions of the original picked elements still apply)
		for ( const auto & pe : pickedElems ) {
			if ( pe.shapeBlock != sb )
				continue;
			PickedElement np = pe;
			if ( pe.type == 1 ) {
				if ( !vremap.contains( pe.e0 ) )
					continue;
				np.e0 = vremap.value( pe.e0 );
			} else if ( pe.type == 2 ) {
				if ( !vremap.contains( pe.e0 ) || !vremap.contains( pe.e1 ) )
					continue;
				np.e0 = vremap.value( pe.e0 );
				np.e1 = vremap.value( pe.e1 );
			} else if ( pe.type == 3 ) {
				if ( !fremap.contains( pe.e0 ) )
					continue;
				np.e0 = fremap.value( pe.e0 );
			}
			newSel.append( np );
		}
		totalV += dupVerts.size();
	}
	if ( macroU )
		model->undoStack->endMacro();

	if ( newSel.isEmpty() ) {
		if ( *lastNewShape >= 0 ) {
			// everything went into new shape(s): hand over like Separate does
			setEditMode( false );
			pickedElems.clear();
			syncObjectSelection( *lastNewShape );
			emit clicked( model->getBlockIndex( *lastNewShape ) );
			emit gizmoStatus( tr( "Duplicated the selection into %1 new shape(s) - press G to move" )
				.arg( newShapeCount ) );
			modelChanged();
			return;
		}
		emit gizmoStatus( capSkipped
			? tr( "Duplicate: would exceed the 65,535-vertex limit of BSTriShape" )
			: tr( "Nothing to duplicate (select verts / faces)" ) );
		return;
	}

	// select the duplicates and start a move; Esc leaves them coincident with
	// the original (still the only selected geometry), Blender-style
	pickedElems = newSel;
	modelChanged();
	gizmoBeginElement( 1 );
	QString note;
	if ( newShapeCount > 0 )
		note = tr( " (+%1 over-limit shape(s) duplicated as new objects)" ).arg( newShapeCount );
	else if ( capSkipped )
		note = tr( " (a shape at the 65,535-vertex limit was skipped)" );
	emit gizmoStatus( tr( "Duplicated %1 vert(s) - move, or Esc to leave in place" ).arg( totalV ) + note );
}

// ---------------------------------------------------------------------------
// Extrude (E) — MODELING_TOOLS_PLAN Phase 1

//! Recompute area-weighted vertex normals for the given verts only (the
//! packed FO4 layout may omit the Normal field entirely — then this no-ops).
//! Tangents are left alone; run Update Tangent Space for a full refresh.
static void tlRecalcNormalsSubset( NifModel * model, const QModelIndex & iShape, const QSet<int> & verts )
{
	const QHash<int, Vector3> acc = tlAccumulateAreaNormals( model, iShape, verts );
	QModelIndex iVD = model->getIndex( iShape, "Vertex Data" );
	for ( auto it = acc.constBegin(); it != acc.constEnd(); ++it ) {
		Vector3 n = it.value();
		if ( n.squaredLength() < 1.0e-16f )
			continue;
		n.normalize();
		QModelIndex row = model->getIndex( iVD, it.key() );
		if ( !model->getItem( row, "Normal" ) )
			continue;	// tolerate an incomplete row rather than warn per vertex
		model->set<ByteVector3>( row, "Normal", n );
	}
}

//! World-space delta -> shape-local delta via the scene node transform
//! (approximation for skinned meshes with a deformed cage — same convention
//! as the redo panels elsewhere).
static Vector3 tlWorldToLocalDelta( Scene * scene, NifModel * model, int block, const Vector3 & d )
{
	Node * nd = scene ? scene->getNode( model, model->getBlockIndex( block ) ) : nullptr;
	if ( !nd )
		return d;
	Transform t = nd->worldTrans();
	Vector3 local = t.rotation.inverted() * d;
	if ( t.scale > 1.0e-6f && t.scale != 1.0f )
		local /= t.scale;
	return local;
}

//! Extrude plan, computed READ-ONLY before the snapshot mutates anything
//! (nifSnapshotOp always pushes, so a failed op must never reach it).
struct TlExtrudePlan
{
	QVector<int> dupVerts;              //!< originals to duplicate, sorted
	QHash<int, int> vremap;             //!< original -> duplicate index
	QVector<int> repointFaces;          //!< region faces re-pointed onto the duplicates
	struct Wall { int a, b; };          //!< boundary edge a->b in cap winding
	QVector<Wall> walls;
	//! Blender vertex extrude: verts that extrude to a bare edge.
	QVector<int> spurVerts;
	QSet<int> capVerts;                 //!< final indices that move with the extrusion
	int oldNV = 0, oldNT = 0, stride = 0;
};

static bool tlExtrudePlanBuild( NifModel * model, const QModelIndex & iShape,
	const QSet<int> & selVerts, const QSet<int> & selFacesX,
	const QVector<QPair<int, int>> & selEdges, TlExtrudePlan & plan, QString & err )
{
	plan = TlExtrudePlan();
	plan.oldNV = model->get<int>( iShape, "Num Vertices" );
	plan.oldNT = model->get<int>( iShape, "Num Triangles" );
	const int dataSize = model->get<int>( iShape, "Data Size" );
	plan.stride = ( plan.oldNV > 0 ) ? ( dataSize - plan.oldNT * 6 ) / plan.oldNV : 0;
	QModelIndex iTris = model->getIndex( iShape, "Triangles" );
	if ( !iTris.isValid() || plan.oldNT < 1 ) {
		err = GLView::tr( "Extrude: unexpected mesh layout" );
		return false;
	}
	QVector<Triangle> tris( plan.oldNT );
	for ( int t = 0; t < plan.oldNT; t++ )
		tris[t] = model->get<Triangle>( model->getIndex( iTris, t ) );

	auto ekey = []( int a, int b ) {
		if ( a > b ) std::swap( a, b );
		return ( quint64( quint32( a ) ) << 32 ) | quint32( b );
	};

	// degenerate scaffold triangles (vertex-extrude spurs, welded leftovers)
	// are edge stand-ins, never region faces
	auto isDegenerate = [&tris]( int t ) {
		const Triangle & tr = tris.at( t );
		return tr[0] == tr[1] || tr[1] == tr[2] || tr[0] == tr[2];
	};

	// region faces: explicit face picks, or faces with every corner selected
	QSet<int> fsel;
	for ( int f : selFacesX )
		if ( f >= 0 && f < plan.oldNT && !isDegenerate( f ) )
			fsel << f;
	if ( !selVerts.isEmpty() )
		for ( int t = 0; t < plan.oldNT; t++ )
			if ( !isDegenerate( t )
				&& selVerts.contains( tris[t][0] ) && selVerts.contains( tris[t][1] )
				&& selVerts.contains( tris[t][2] ) )
				fsel << t;

	QSet<int> dupSet;
	if ( !fsel.isEmpty() ) {
		// region mode: boundary = edges used by exactly one region face; those
		// verts split, interior verts ride along with the cap
		QHash<quint64, int> edgeUse;
		for ( int f : std::as_const( fsel ) ) {
			const Triangle & t = tris.at( f );
			edgeUse[ekey( t[0], t[1] )]++;
			edgeUse[ekey( t[1], t[2] )]++;
			edgeUse[ekey( t[2], t[0] )]++;
		}
		for ( int f : std::as_const( fsel ) ) {
			const Triangle & t = tris.at( f );
			for ( int e = 0; e < 3; e++ ) {
				const int a = t[e], b = t[( e + 1 ) % 3];
				if ( edgeUse.value( ekey( a, b ) ) == 1 ) {
					plan.walls.append( { a, b } );	// a->b in cap winding
					dupSet << a << b;
				}
			}
		}
		plan.repointFaces = QVector<int>( fsel.constBegin(), fsel.constEnd() );
		std::sort( plan.repointFaces.begin(), plan.repointFaces.end() );
	} else {
		// edge-run mode: explicit edge picks, else mesh edges induced by the
		// selected verts; the run extrudes to a ribbon of wall quads
		QVector<QPair<int, int>> edges = selEdges;
		if ( edges.isEmpty() && !selVerts.isEmpty() ) {
			QSet<quint64> seen;
			for ( int t = 0; t < plan.oldNT; t++ ) {
				for ( int e = 0; e < 3; e++ ) {
					const int a = tris[t][e], b = tris[t][( e + 1 ) % 3];
					if ( a != b && selVerts.contains( a ) && selVerts.contains( b )
						&& !seen.contains( ekey( a, b ) ) ) {
						seen << ekey( a, b );
						edges.append( { a, b } );
					}
				}
			}
		}
		// orient each edge by the winding of one adjacent face so the ribbon
		// faces the same way as the surrounding surface
		QHash<quint64, QPair<int, int>> winding;
		for ( int t = 0; t < plan.oldNT; t++ )
			for ( int e = 0; e < 3; e++ ) {
				const int a = tris[t][e], b = tris[t][( e + 1 ) % 3];
				if ( a != b && !winding.contains( ekey( a, b ) ) )
					winding.insert( ekey( a, b ), { a, b } );
			}
		QSet<quint64> seenE;
		QSet<int> covered;
		for ( const auto & ed : std::as_const( edges ) ) {
			if ( ed.first == ed.second )
				continue;	// a degenerate self-edge can't extrude
			const quint64 k = ekey( ed.first, ed.second );
			if ( seenE.contains( k ) )
				continue;
			seenE << k;
			const auto w = winding.value( k, ed );
			plan.walls.append( { w.first, w.second } );
			dupSet << ed.first << ed.second;
			covered << ed.first << ed.second;
		}
		// verts not on any extruded edge are Blender vertex extrudes: they pull
		// out a bare edge, realised as a zero-area scaffold triangle
		for ( int v : selVerts ) {
			if ( !covered.contains( v ) ) {
				plan.spurVerts.append( v );
				dupSet << v;
			}
		}
		std::sort( plan.spurVerts.begin(), plan.spurVerts.end() );
		if ( dupSet.isEmpty() ) {
			err = GLView::tr( "Extrude: nothing to extrude" );
			return false;
		}
	}
	if ( dupSet.isEmpty() && fsel.isEmpty() ) {
		err = GLView::tr( "Extrude: nothing to extrude" );
		return false;
	}
	if ( plan.oldNV + dupSet.size() > 0xFFFF ) {
		err = GLView::tr( "Extrude: would exceed the 65,535-vertex limit of BSTriShape" );
		return false;
	}
	plan.dupVerts = QVector<int>( dupSet.constBegin(), dupSet.constEnd() );
	std::sort( plan.dupVerts.begin(), plan.dupVerts.end() );
	for ( int i = 0; i < plan.dupVerts.size(); i++ )
		plan.vremap.insert( plan.dupVerts.at( i ), plan.oldNV + i );
	// the cap = duplicated boundary verts + (region mode) the interior verts
	for ( int i = 0; i < plan.dupVerts.size(); i++ )
		plan.capVerts << plan.oldNV + i;
	for ( int f : std::as_const( plan.repointFaces ) ) {
		const Triangle & t = tris.at( f );
		for ( int c = 0; c < 3; c++ )
			if ( !plan.vremap.contains( t[c] ) )
				plan.capVerts << t[c];
	}
	return true;
}

//! Mutate the mesh per the plan (run inside nifSnapshotOp): duplicate the
//! boundary verts, re-point the region faces, stitch the side walls, offset
//! the cap and refresh normals/bounds.
static void tlExtrudeApplyPlan( NifModel * model, const QModelIndex & iShape,
	const TlExtrudePlan & plan, const Vector3 & localOffset, bool flipNormals )
{
	QModelIndex iVD = model->getIndex( iShape, "Vertex Data" );
	QModelIndex iTris = model->getIndex( iShape, "Triangles" );
	if ( !iVD.isValid() || !iTris.isValid() )
		return;
	// suppress the per-leaf dataChanged storm and any mid-mutation view
	// reactions; one dataChanged for the shape goes out at the end
	model->setState( BaseModel::Processing );

	// append the duplicated verts (verbatim rows: UVs, weights, colors copy)
	const int addNV = plan.dupVerts.size();
	model->set<int>( iShape, "Num Vertices", plan.oldNV + addNV );
	model->updateArraySize( iVD );
	for ( int i = 0; i < addNV; i++ )
		tlCopyItemValues( model, model->getIndex( iVD, plan.dupVerts.at( i ) ),
			model->getIndex( iVD, plan.oldNV + i ) );

	// re-point the region faces onto the duplicates: the surface detaches and
	// becomes the moving cap while the surrounding mesh keeps the originals
	for ( int f : std::as_const( plan.repointFaces ) ) {
		Triangle tri = model->get<Triangle>( model->getIndex( iTris, f ) );
		bool changed = false;
		for ( int c = 0; c < 3; c++ ) {
			auto it = plan.vremap.constFind( tri[c] );
			if ( it != plan.vremap.constEnd() ) {
				tri[c] = quint16( it.value() );
				changed = true;
			}
		}
		if ( changed )
			model->set<Triangle>( model->getIndex( iTris, f ), tri );
	}

	// side walls: boundary edge a->b (cap winding) gets the quad a,b,b',a' as
	// two outward-facing triangles (a,b,b') + (a,b',a'); vertex spurs get one
	// zero-area scaffold triangle (v, v', v') that draws as the new edge
	const int addNT = plan.walls.size() * 2 + plan.spurVerts.size();
	if ( addNT > 0 ) {
		model->set<int>( iShape, "Num Triangles", plan.oldNT + addNT );
		model->updateArraySize( iTris );
		int t = plan.oldNT;
		for ( const TlExtrudePlan::Wall & w : std::as_const( plan.walls ) ) {
			const quint16 a = quint16( w.a ), b = quint16( w.b );
			const quint16 a2 = quint16( plan.vremap.value( w.a ) );
			const quint16 b2 = quint16( plan.vremap.value( w.b ) );
			Triangle t1( a, b, b2 ), t2( a, b2, a2 );
			if ( flipNormals ) {
				t1 = Triangle( a, b2, b );
				t2 = Triangle( a, a2, b2 );
			}
			model->set<Triangle>( model->getIndex( iTris, t++ ), t1 );
			model->set<Triangle>( model->getIndex( iTris, t++ ), t2 );
		}
		for ( int v : std::as_const( plan.spurVerts ) ) {
			const quint16 d = quint16( plan.vremap.value( v ) );
			model->set<Triangle>( model->getIndex( iTris, t++ ), Triangle( quint16( v ), d, d ) );
		}
	}
	if ( plan.stride > 0 )
		model->set<int>( iShape, "Data Size",
			( plan.oldNV + addNV ) * plan.stride + ( plan.oldNT + addNT ) * 6 );

	// offset the cap
	if ( !( localOffset == Vector3() ) ) {
		for ( int v : plan.capVerts ) {
			Vector3 p = model->get<Vector3>( model->getIndex( iVD, v ), "Vertex" );
			tlSetVertexLocal( model, iShape, v, p + localOffset );
		}
	}

	// refresh normals of everything the extrusion touched (cap + the original
	// boundary ring that now borders the walls)
	QSet<int> touched = plan.capVerts;
	for ( int v : std::as_const( plan.dupVerts ) )
		touched << v;
	tlRecalcNormalsSubset( model, iShape, touched );
	tlUpdateBounds( model, iShape );
	model->restoreState();
	model->dataChanged( QModelIndex( iShape ), QModelIndex( iShape ) );
}

// ---------------------------------------------------------------------------
// Fill (F) / Bridge Edge Loops — MODELING_TOOLS_PLAN Phase 2

//! An ordered run of rim vertices (closed = ring). The order follows the
//! HOLE direction (reverse of the adjacent surface winding), so a cap wound
//! in loop order faces the same way as the surrounding surface.
struct TlLoop
{
	QVector<int> verts;
	bool closed = false;
};

//! Extract ordered rim loops from the selection: explicit edge picks if any, else the mesh boundary edges
//! (exactly one adjacent non-degenerate face) whose both endpoints are selected.
static bool tlExtractLoops( NifModel * model, const QModelIndex & iShape,
	const QSet<int> & selVerts, const QVector<QPair<int, int>> & selEdges,
	QVector<TlLoop> & loops, QString & err )
{
	loops.clear();
	QModelIndex iTris = model->getIndex( iShape, "Triangles" );
	const int numTris = model->get<int>( iShape, "Num Triangles" );
	if ( !iTris.isValid() || numTris < 1 ) {
		err = GLView::tr( "Fill/Bridge: unexpected mesh layout" );
		return false;
	}
	QVector<Triangle> tris( numTris );
	for ( int t = 0; t < numTris; t++ )
		tris[t] = model->get<Triangle>( model->getIndex( iTris, t ) );

	auto ekey = []( int a, int b ) {
		if ( a > b ) std::swap( a, b );
		return ( quint64( quint32( a ) ) << 32 ) | quint32( b );
	};
	auto degenerate = []( const Triangle & t ) {
		return t[0] == t[1] || t[1] == t[2] || t[0] == t[2];
	};

	// surface winding of each undirected edge (first non-degenerate face wins)
	QHash<quint64, QPair<int, int>> winding;
	QHash<quint64, int> useCount;
	for ( int t = 0; t < numTris; t++ ) {
		if ( degenerate( tris.at( t ) ) )
			continue;
		for ( int e = 0; e < 3; e++ ) {
			const int a = tris[t][e], b = tris[t][( e + 1 ) % 3];
			useCount[ekey( a, b )]++;
			if ( !winding.contains( ekey( a, b ) ) )
				winding.insert( ekey( a, b ), { a, b } );
		}
	}

	// candidate rim edges, directed along the HOLE (reverse surface winding)
	QHash<int, int> next;           // from -> to
	QSet<int> hasIncoming;
	auto addDirected = [&]( int from, int to, QString & e2 ) {
		if ( next.contains( from ) && next.value( from ) != to ) {
			e2 = GLView::tr( "Fill/Bridge: the selected rim is non-manifold (a vertex joins 3+ rim edges)" );
			return false;
		}
		next.insert( from, to );
		hasIncoming << to;
		return true;
	};
	if ( !selEdges.isEmpty() ) {
		QSet<quint64> seen;
		for ( const auto & ed : selEdges ) {
			if ( ed.first == ed.second || seen.contains( ekey( ed.first, ed.second ) ) )
				continue;
			seen << ekey( ed.first, ed.second );
			const auto w = winding.value( ekey( ed.first, ed.second ), ed );
			if ( !addDirected( w.second, w.first, err ) )
				return false;
		}
	} else {
		for ( auto it = useCount.constBegin(); it != useCount.constEnd(); ++it ) {
			if ( it.value() != 1 )
				continue;	// interior edge
			const auto w = winding.value( it.key() );
			if ( !selVerts.contains( w.first ) || !selVerts.contains( w.second ) )
				continue;
			if ( !addDirected( w.second, w.first, err ) )
				return false;
		}
	}
	if ( next.isEmpty() ) {
		err = GLView::tr( "Fill/Bridge: select the rim of a hole (boundary vertices or edges)" );
		return false;
	}

	// chain: open runs start at verts with no incoming edge, the rest are rings
	QSet<int> visited;
	auto walk = [&]( int start, bool closed ) {
		TlLoop loop;
		loop.closed = closed;
		int v = start;
		while ( true ) {
			loop.verts.append( v );
			visited << v;
			auto it = next.constFind( v );
			if ( it == next.constEnd() )
				break;
			v = it.value();
			if ( v == start ) {
				loop.closed = true;
				break;
			}
			if ( visited.contains( v ) )
				break;	// merged into an earlier walk (shouldn't happen when manifold)
		}
		if ( loop.verts.size() >= 2 )
			loops.append( loop );
	};
	for ( auto it = next.constBegin(); it != next.constEnd(); ++it )
		if ( !hasIncoming.contains( it.key() ) )
			walk( it.key(), false );
	for ( auto it = next.constBegin(); it != next.constEnd(); ++it )
		if ( !visited.contains( it.key() ) )
			walk( it.key(), true );
	if ( loops.isEmpty() ) {
		err = GLView::tr( "Fill/Bridge: no usable rim loop in the selection" );
		return false;
	}
	return true;
}

//! Newell plane normal of an ordered polygon
static Vector3 tlNewellNormal( const QVector<Vector3> & p )
{
	Vector3 n;
	for ( int i = 0; i < p.size(); i++ ) {
		const Vector3 & a = p.at( i );
		const Vector3 & b = p.at( ( i + 1 ) % p.size() );
		n[0] += ( a[1] - b[1] ) * ( a[2] + b[2] );
		n[1] += ( a[2] - b[2] ) * ( a[0] + b[0] );
		n[2] += ( a[0] - b[0] ) * ( a[1] + b[1] );
	}
	return n;
}

//! Ear-clip an ordered (closed) polygon; returns triangles as loop-order
//! index triples, wound in loop order. Falls back to a fan when stuck
//! (degenerate/self-intersecting rims still produce something usable).
static QVector<Triangle> tlEarClip( const QVector<Vector3> & poly )
{
	QVector<Triangle> out;
	const int n = poly.size();
	if ( n < 3 )
		return out;
	// project onto the dominant plane of the Newell normal
	Vector3 nrm = tlNewellNormal( poly );
	int drop = 2;
	if ( std::fabs( nrm[0] ) >= std::fabs( nrm[1] ) && std::fabs( nrm[0] ) >= std::fabs( nrm[2] ) )
		drop = 0;
	else if ( std::fabs( nrm[1] ) >= std::fabs( nrm[2] ) )
		drop = 1;
	const int ax = ( drop + 1 ) % 3, ay = ( drop + 2 ) % 3;
	const float sign = ( nrm[drop] >= 0.0f ) ? 1.0f : -1.0f;
	QVector<QPointF> p2( n );
	for ( int i = 0; i < n; i++ )
		p2[i] = QPointF( poly.at( i )[ax], sign * poly.at( i )[ay] );
	auto cross2 = []( const QPointF & o, const QPointF & a, const QPointF & b ) {
		return ( a.x() - o.x() ) * ( b.y() - o.y() ) - ( a.y() - o.y() ) * ( b.x() - o.x() );
	};
	QVector<int> idx( n );
	for ( int i = 0; i < n; i++ )
		idx[i] = i;
	int guard = 0;
	while ( idx.size() > 3 && guard < n * n ) {
		bool clipped = false;
		for ( int i = 0; i < idx.size(); i++ ) {
			const int i0 = idx.at( ( i + idx.size() - 1 ) % idx.size() );
			const int i1 = idx.at( i );
			const int i2 = idx.at( ( i + 1 ) % idx.size() );
			if ( cross2( p2[i0], p2[i1], p2[i2] ) <= 0.0 )
				continue;	// reflex
			bool ear = true;
			for ( int j : std::as_const( idx ) ) {
				if ( j == i0 || j == i1 || j == i2 )
					continue;
				if ( cross2( p2[i0], p2[i1], p2[j] ) > 0.0
					&& cross2( p2[i1], p2[i2], p2[j] ) > 0.0
					&& cross2( p2[i2], p2[i0], p2[j] ) > 0.0 ) {
					ear = false;
					break;
				}
			}
			if ( ear ) {
				out.append( Triangle( quint16( i0 ), quint16( i1 ), quint16( i2 ) ) );
				idx.removeAt( i );
				clipped = true;
				break;
			}
			guard++;
		}
		if ( !clipped )
			break;	// stuck: fan the remainder below
	}
	if ( idx.size() == 3 ) {
		out.append( Triangle( quint16( idx[0] ), quint16( idx[1] ), quint16( idx[2] ) ) );
	} else {
		for ( int i = 1; i + 1 < idx.size(); i++ )
			out.append( Triangle( quint16( idx[0] ), quint16( idx[i] ), quint16( idx[i + 1] ) ) );
	}
	return out;
}

//! Fill dst's row with an interpolation of rows va and vb (t = 0..1):
//! position, UV, normal/tangent (renormalized) and bone weights (merged,
//! top 4, renormalized); everything else copies from va.
static void tlWriteLerpVertex( NifModel * model, const QModelIndex & iShape,
	int dst, int va, int vb, float t )
{
	QModelIndex iVD = model->getIndex( iShape, "Vertex Data" );
	QModelIndex rowA = model->getIndex( iVD, va );
	QModelIndex rowB = model->getIndex( iVD, vb );
	QModelIndex rowD = model->getIndex( iVD, dst );
	if ( !rowA.isValid() || !rowB.isValid() || !rowD.isValid() )
		return;
	tlCopyItemValues( model, rowA, rowD );
	const Vector3 pa = model->get<Vector3>( rowA, "Vertex" );
	const Vector3 pb = model->get<Vector3>( rowB, "Vertex" );
	tlSetVertexLocal( model, iShape, dst, pa + ( pb - pa ) * t );
	if ( model->getItem( rowA, "UV" ) ) {
		Vector2 uv = model->get<Vector2>( rowA, "UV" ) * ( 1.0f - t )
			+ model->get<Vector2>( rowB, "UV" ) * t;
		model->set<HalfVector2>( rowD, "UV", HalfVector2( uv ) );
	}
	for ( const char * attr : { "Normal", "Tangent" } ) {
		if ( !model->getItem( rowA, attr ) )
			continue;
		Vector3 v = model->get<Vector3>( rowA, attr ) * ( 1.0f - t )
			+ model->get<Vector3>( rowB, attr ) * t;
		if ( v.squaredLength() > 1.0e-12f ) {
			v.normalize();
			model->set<ByteVector3>( rowD, attr, v );
		}
	}
	if ( model->getItem( rowA, "Bone Weights" ) ) {
		QHash<int, float> acc;
		for ( int side = 0; side < 2; side++ ) {
			const QModelIndex & row = side ? rowB : rowA;
			const float scale = side ? t : ( 1.0f - t );
			QModelIndex iW = model->getIndex( row, "Bone Weights" );
			QModelIndex iI = model->getIndex( row, "Bone Indices" );
			for ( int j = 0; j < 4; j++ ) {
				const float w = model->get<float>( model->getIndex( iW, j ) ) * scale;
				if ( w > 0.0f )
					acc[int( model->get<quint8>( model->getIndex( iI, j ) ) )] += w;
			}
		}
		QVector<QPair<int, float>> weights;
		for ( auto it = acc.constBegin(); it != acc.constEnd(); ++it )
			weights.append( { it.key(), it.value() } );
		std::sort( weights.begin(), weights.end(),
			[]( const auto & a, const auto & b ) { return a.second > b.second; } );
		while ( weights.size() > 4 )
			weights.removeLast();
		float sum = 0.0f;
		for ( const auto & w : std::as_const( weights ) )
			sum += w.second;
		QModelIndex iW = model->getIndex( rowD, "Bone Weights" );
		QModelIndex iI = model->getIndex( rowD, "Bone Indices" );
		for ( int j = 0; j < 4; j++ ) {
			const bool on = ( j < weights.size() && sum > 0.0f );
			model->set<float>( model->getIndex( iW, j ), on ? weights.at( j ).second / sum : 0.0f );
			model->set<quint8>( model->getIndex( iI, j ), quint8( on ? weights.at( j ).first : 0 ) );
		}
	}
}

//! Three-source generalization of tlWriteLerpVertex: dst = u*va + v*vb + w*vc
//! (barycentric). Attributes interpolate the same way (normals/tangents
//! renormalized, bone weights merged / top-4 / renormalized).
static void tlWriteBaryVertex( NifModel * model, const QModelIndex & iShape,
	int dst, int va, int vb, int vc, const Vector3 & bary )
{
	QModelIndex iVD = model->getIndex( iShape, "Vertex Data" );
	QModelIndex rows[3] = { model->getIndex( iVD, va ), model->getIndex( iVD, vb ),
		model->getIndex( iVD, vc ) };
	QModelIndex rowD = model->getIndex( iVD, dst );
	if ( !rows[0].isValid() || !rows[1].isValid() || !rows[2].isValid() || !rowD.isValid() )
		return;
	tlCopyItemValues( model, rows[0], rowD );
	Vector3 p;
	for ( int k = 0; k < 3; k++ )
		p += model->get<Vector3>( rows[k], "Vertex" ) * bary[k];
	tlSetVertexLocal( model, iShape, dst, p );
	if ( model->getItem( rows[0], "UV" ) ) {
		Vector2 uv;
		for ( int k = 0; k < 3; k++ )
			uv += model->get<Vector2>( rows[k], "UV" ) * bary[k];
		model->set<HalfVector2>( rowD, "UV", HalfVector2( uv ) );
	}
	for ( const char * attr : { "Normal", "Tangent" } ) {
		if ( !model->getItem( rows[0], attr ) )
			continue;
		Vector3 v;
		for ( int k = 0; k < 3; k++ )
			v += model->get<Vector3>( rows[k], attr ) * bary[k];
		if ( v.squaredLength() > 1.0e-12f ) {
			v.normalize();
			model->set<ByteVector3>( rowD, attr, v );
		}
	}
	if ( model->getItem( rows[0], "Bone Weights" ) ) {
		QHash<int, float> acc;
		for ( int k = 0; k < 3; k++ ) {
			QModelIndex iW = model->getIndex( rows[k], "Bone Weights" );
			QModelIndex iI = model->getIndex( rows[k], "Bone Indices" );
			for ( int j = 0; j < 4; j++ ) {
				const float w = model->get<float>( model->getIndex( iW, j ) ) * bary[k];
				if ( w > 0.0f )
					acc[int( model->get<quint8>( model->getIndex( iI, j ) ) )] += w;
			}
		}
		QVector<QPair<int, float>> weights;
		for ( auto it = acc.constBegin(); it != acc.constEnd(); ++it )
			weights.append( { it.key(), it.value() } );
		std::sort( weights.begin(), weights.end(),
			[]( const auto & a, const auto & b ) { return a.second > b.second; } );
		while ( weights.size() > 4 )
			weights.removeLast();
		float sum = 0.0f;
		for ( const auto & w : std::as_const( weights ) )
			sum += w.second;
		QModelIndex iW = model->getIndex( rowD, "Bone Weights" );
		QModelIndex iI = model->getIndex( rowD, "Bone Indices" );
		for ( int j = 0; j < 4; j++ ) {
			const bool on = ( j < weights.size() && sum > 0.0f );
			model->set<float>( model->getIndex( iW, j ), on ? weights.at( j ).second / sum : 0.0f );
			model->set<quint8>( model->getIndex( iI, j ), quint8( on ? weights.at( j ).first : 0 ) );
		}
	}
}

//! In-place undo for operators that only APPEND verts/triangles and refresh normals of existing verts (Fill,
//! Bridge): redo runs the op's apply closure, undo shrinks the arrays back and restores the saved normals and
//! Data Size — instant, no snapshot reload.
class TlMeshGrowCommand final : public QUndoCommand
{
public:
	TlMeshGrowCommand( NifModel * model, const QModelIndex & iShape,
		const QSet<int> & touchedVerts, const QString & text,
		std::function<void()> applyFn )
		: nif( model ), block( iShape ), apply( std::move( applyFn ) )
	{
		setText( text );
		oldNV = nif->get<int>( iShape, "Num Vertices" );
		oldNT = nif->get<int>( iShape, "Num Triangles" );
		oldDataSize = nif->get<int>( iShape, "Data Size" );
		QModelIndex iVD = nif->getIndex( iShape, "Vertex Data" );
		const bool hasNormals = iVD.isValid()
			&& nif->getItem( nif->getIndex( iVD, 0 ), "Normal" );
		if ( hasNormals )
			for ( int v : touchedVerts )
				if ( v >= 0 && v < oldNV )
					savedNrm.append( { v, nif->get<Vector3>( nif->getIndex( iVD, v ), "Normal" ) } );
		seg.capture( nif, iShape );
	}

	void redo() override
	{
		if ( QModelIndex( block ).isValid() && apply ) {
			apply();
			tlSyncSegments( nif, QModelIndex( block ), oldNT );
		}
	}

	void undo() override
	{
		QModelIndex iShape( block );
		if ( !iShape.isValid() )
			return;
		nif->setState( BaseModel::Processing );
		QModelIndex iVD = nif->getIndex( iShape, "Vertex Data" );
		QModelIndex iTris = nif->getIndex( iShape, "Triangles" );
		nif->set<int>( iShape, "Num Triangles", oldNT );
		nif->updateArraySize( iTris );
		nif->set<int>( iShape, "Num Vertices", oldNV );
		nif->updateArraySize( iVD );
		for ( const auto & sn : std::as_const( savedNrm ) ) {
			QModelIndex row = nif->getIndex( iVD, sn.first );
			if ( nif->getItem( row, "Normal" ) )
				nif->set<ByteVector3>( row, "Normal", sn.second );
		}
		nif->set<int>( iShape, "Data Size", oldDataSize );
		seg.restore( nif, iShape );
		nif->restoreState();
		nif->dataChanged( iShape, iShape );
	}

private:
	NifModel * nif;
	QPersistentModelIndex block;
	std::function<void()> apply;
	int oldNV = 0, oldNT = 0, oldDataSize = 0;
	QVector<QPair<int, Vector3>> savedNrm;
	TlSegmentSnapshot seg;
};

//! In-place undo for Extrude (no whole-model snapshot, so no reload flash on Ctrl+Z or redo-panel scrubbing):
//! redo applies the plan, undo shrinks the arrays back and restores the re-pointed triangles, moved positions,
//! refreshed normals, Data Size and bounds.
class TlExtrudeCommand final : public QUndoCommand
{
public:
	//! applyFn: the actual mutation (extrude / inset — anything the plan's
	//! capture covers: appends + region re-point + moves of the touched verts)
	TlExtrudeCommand( NifModel * model, const QModelIndex & iShape,
		const TlExtrudePlan & extrudePlan, const QString & text,
		std::function<void()> applyFn )
		: nif( model ), block( iShape ), plan( extrudePlan ), apply( std::move( applyFn ) )
	{
		setText( text );
		// capture the before-state an in-place undo needs
		QModelIndex iVD = nif->getIndex( iShape, "Vertex Data" );
		QModelIndex iTris = nif->getIndex( iShape, "Triangles" );
		oldDataSize = nif->get<int>( iShape, "Data Size" );
		QModelIndex iBound = nif->getIndex( iShape, "Bounding Sphere" );
		if ( iBound.isValid() ) {
			boundCenter = nif->get<Vector3>( iBound, "Center" );
			boundRadius = nif->get<float>( iBound, "Radius" );
		}
		for ( int f : plan.repointFaces )
			savedTris.append( { f, nif->get<Triangle>( nif->getIndex( iTris, f ) ) } );
		QSet<int> touched;	// original verts the op moves / re-lights
		for ( int v : plan.capVerts )
			if ( v < plan.oldNV )
				touched << v;
		for ( int v : plan.dupVerts )
			touched << v;
		const bool hasNormals = iVD.isValid()
			&& nif->getItem( nif->getIndex( iVD, 0 ), "Normal" );
		for ( int v : touched ) {
			QModelIndex row = nif->getIndex( iVD, v );
			savedPos.append( { v, nif->get<Vector3>( row, "Vertex" ) } );
			if ( hasNormals )
				savedNrm.append( { v, nif->get<Vector3>( row, "Normal" ) } );
		}
		seg.capture( nif, iShape );
	}

	void redo() override
	{
		if ( QModelIndex( block ).isValid() && apply ) {
			apply();
			tlSyncSegments( nif, QModelIndex( block ), plan.oldNT );
		}
	}

	void undo() override
	{
		QModelIndex iShape( block );
		if ( !iShape.isValid() )
			return;
		nif->setState( BaseModel::Processing );
		QModelIndex iVD = nif->getIndex( iShape, "Vertex Data" );
		QModelIndex iTris = nif->getIndex( iShape, "Triangles" );
		// drop the appended geometry (walls/scaffolds first, then the dup verts)
		nif->set<int>( iShape, "Num Triangles", plan.oldNT );
		nif->updateArraySize( iTris );
		nif->set<int>( iShape, "Num Vertices", plan.oldNV );
		nif->updateArraySize( iVD );
		// restore the re-pointed region faces
		for ( const auto & st : std::as_const( savedTris ) )
			nif->set<Triangle>( nif->getIndex( iTris, st.first ), st.second );
		// restore moved positions and refreshed normals of the original verts
		for ( const auto & sp : std::as_const( savedPos ) )
			tlSetVertexLocal( nif, iShape, sp.first, sp.second );
		for ( const auto & sn : std::as_const( savedNrm ) ) {
			QModelIndex row = nif->getIndex( iVD, sn.first );
			if ( nif->getItem( row, "Normal" ) )
				nif->set<ByteVector3>( row, "Normal", sn.second );
		}
		nif->set<int>( iShape, "Data Size", oldDataSize );
		QModelIndex iBound = nif->getIndex( iShape, "Bounding Sphere" );
		if ( iBound.isValid() ) {
			nif->set<Vector3>( iBound, "Center", boundCenter );
			nif->set<float>( iBound, "Radius", boundRadius );
		}
		seg.restore( nif, iShape );
		nif->restoreState();
		nif->dataChanged( iShape, iShape );
	}

private:
	NifModel * nif;
	QPersistentModelIndex block;
	TlExtrudePlan plan;
	std::function<void()> apply;
	int oldDataSize = 0;
	Vector3 boundCenter;
	float boundRadius = 0.0f;
	QVector<QPair<int, Triangle>> savedTris;
	QVector<QPair<int, Vector3>> savedPos;
	QVector<QPair<int, Vector3>> savedNrm;
	TlSegmentSnapshot seg;
};


void GLView::extrudeRegion()
{
	if ( !model || !editMode || pickedElems.isEmpty() ) {
		emit gizmoStatus( tr( "Extrude needs a selection in edit mode" ) );
		return;
	}
	if ( gizmoMode != 0 )
		return;
	// v1: one shape at a time
	const int sb = pickedElems.first().shapeBlock;
	for ( const PickedElement & pe : std::as_const( pickedElems ) ) {
		if ( pe.shapeBlock != sb ) {
			emit gizmoStatus( tr( "Extrude works on one mesh at a time" ) );
			return;
		}
	}
	QModelIndex iShape = model->getBlockIndex( sb );
	if ( !model->blockInherits( iShape, "BSTriShape" ) ) {
		emit gizmoStatus( tr( "Extrude is supported on FO4 (BSTriShape) meshes only" ) );
		return;
	}
	const QSet<int> sv = pickedVertexRefs().value( sb );
	QSet<int> sfx;
	QVector<QPair<int, int>> sedges;
	for ( const PickedElement & pe : std::as_const( pickedElems ) ) {
		if ( pe.type == 3 )
			sfx << pe.e0;
		else if ( pe.type == 2 )
			sedges.append( { pe.e0, pe.e1 } );
	}

	TlExtrudePlan plan;
	QString err;
	if ( !tlExtrudePlanBuild( model, iShape, sv, sfx, sedges, plan, err ) ) {
		emit gizmoStatus( err );
		return;
	}

	extrudeSeed = pickedElems;
	extrudeUndoIndexBase = ( model->undoStack ) ? model->undoStack->index() : -1;
	extrudeTouchedShape = sb;
	extrudeTouchedVerts = plan.capVerts;
	for ( int v : std::as_const( plan.dupVerts ) )
		extrudeTouchedVerts << v;
	// in-place undo command (push applies via redo): Ctrl+Z and redo-panel
	// scrubbing stay instant, with no whole-model snapshot reload
	const QPersistentModelIndex pShapeEx( iShape );
	if ( model->undoStack )
		model->undoStack->push( new TlExtrudeCommand( model, iShape, plan, tr( "Extrude" ),
			[this, pShapeEx, plan]() {
				tlExtrudeApplyPlan( model, QModelIndex( pShapeEx ), plan, Vector3(), false );
			} ) );
	else
		tlExtrudeApplyPlan( model, iShape, plan, Vector3(), false );

	// select the cap: verts/edges remap onto the duplicates, region faces were
	// re-pointed in place so face picks stay valid
	auto capSelection = [this]( const TlExtrudePlan & p ) {
		QVector<PickedElement> sel;
		sel.reserve( lastOpExSeed.size() + extrudeSeed.size() );
		const QVector<PickedElement> & src = extrudeSeed;
		for ( const PickedElement & pe : src ) {
			PickedElement np = pe;
			if ( pe.type == 1 ) {
				np.e0 = p.vremap.value( pe.e0, pe.e0 );
			} else if ( pe.type == 2 ) {
				np.e0 = p.vremap.value( pe.e0, pe.e0 );
				np.e1 = p.vremap.value( pe.e1, pe.e1 );
			}
			sel.append( np );
		}
		return sel;
	};
	pickedElems = capSelection( plan );
	modelChanged();

	// the re-run callback rebuilds the plan from the seed selection and applies
	// the offset inside one snapshot (proper normals, single undo entry)
	lastOpExRerun = [this, sb, sv, sfx, sedges, capSelection]( const QVector<TlOpParam> & ps ) {
		QModelIndex iS = model->getBlockIndex( sb );
		TlExtrudePlan p2;
		QString e2;
		if ( !iS.isValid() || !tlExtrudePlanBuild( model, iS, sv, sfx, sedges, p2, e2 ) )
			return;
		const Vector3 world( float( ps.value( 0 ).value ), float( ps.value( 1 ).value ),
			float( ps.value( 2 ).value ) );
		const bool flip = ( ps.value( 3 ).value != 0.0 );
		const Vector3 local = tlWorldToLocalDelta( scene, model, sb, world );
		const QPersistentModelIndex pS( iS );
		if ( model->undoStack )
			model->undoStack->push( new TlExtrudeCommand( model, iS, p2, tr( "Extrude" ),
				[this, pS, p2, local, flip]() {
					tlExtrudeApplyPlan( model, QModelIndex( pS ), p2, local, flip );
				} ) );
		else
			tlExtrudeApplyPlan( model, iS, p2, local, flip );
		pickedElems = capSelection( p2 );
		modelChanged();
	};

	// chain a modal move on the cap; its commit/cancel arms the redo panel
	extrudeChainArmed = true;
	if ( !gizmoBeginElement( 1 ) ) {
		extrudeChainArmed = false;
		armExtrudeRedoPanel( Vector3() );
	}
	emit gizmoStatus( tr( "Extruded %1 vert(s), %2 wall tri(s) - move, Esc leaves in place" )
		.arg( plan.dupVerts.size() ).arg( plan.walls.size() * 2 ) );
}

void GLView::armExtrudeRedoPanel( const Vector3 & worldDelta )
{
	QVector<TlOpParam> ps( 4 );
	static const char * axisNames[3] = { QT_TR_NOOP( "Move X" ), "Y", "Z" };
	for ( int i = 0; i < 3; i++ ) {
		ps[i].label = tr( axisNames[i] );
		ps[i].type = TlOpParam::Float;
		ps[i].value = double( worldDelta[i] );
		ps[i].step = 0.01;
		ps[i].decimals = 4;
	}
	ps[3].label = tr( "Flip Normals" );
	ps[3].type = TlOpParam::Bool;
	ps[3].value = 0.0;
	const int steps = ( model && model->undoStack && extrudeUndoIndexBase >= 0 )
		? model->undoStack->index() - extrudeUndoIndexBase : 1;
	armOperatorPanelEx( tr( "Extrude Region and Move" ), ps, std::max( steps, 1 ), extrudeSeed );
	// NOTE: no eager consolidation — the chained move already refreshed the
	// normals inside its own transaction, and with TlExtrudeCommand both undo
	// paths are in-place anyway (no snapshot, no reload flash).
}

//! Cap one closed rim loop (ear-clip in the loop's best-fit plane). The loop order follows the hole direction,
//! so loop-order winding faces like the surrounding surface; flip reverses it.
static void tlFillApply( NifModel * model, const QModelIndex & iShape,
	const QVector<int> & loop, bool flipNormals )
{
	QModelIndex iVD = model->getIndex( iShape, "Vertex Data" );
	QModelIndex iTris = model->getIndex( iShape, "Triangles" );
	if ( !iVD.isValid() || !iTris.isValid() || loop.size() < 3 )
		return;
	QVector<Vector3> pos( loop.size() );
	for ( int i = 0; i < loop.size(); i++ )
		pos[i] = model->get<Vector3>( model->getIndex( iVD, loop.at( i ) ), "Vertex" );
	const QVector<Triangle> cap = tlEarClip( pos );	// loop-order indices
	if ( cap.isEmpty() )
		return;
	model->setState( BaseModel::Processing );
	const int numVerts = model->get<int>( iShape, "Num Vertices" );
	const int oldNT = model->get<int>( iShape, "Num Triangles" );
	const int dataSize = model->get<int>( iShape, "Data Size" );
	const int stride = ( numVerts > 0 ) ? ( dataSize - oldNT * 6 ) / numVerts : 0;
	model->set<int>( iShape, "Num Triangles", oldNT + cap.size() );
	model->updateArraySize( iTris );
	for ( int t = 0; t < cap.size(); t++ ) {
		Triangle m( quint16( loop.at( cap[t][0] ) ), quint16( loop.at( cap[t][1] ) ),
			quint16( loop.at( cap[t][2] ) ) );
		if ( flipNormals )
			std::swap( m[1], m[2] );
		model->set<Triangle>( model->getIndex( iTris, oldNT + t ), m );
	}
	if ( stride > 0 )
		model->set<int>( iShape, "Data Size",
			numVerts * stride + ( oldNT + cap.size() ) * 6 );
	tlRecalcNormalsSubset( model, iShape,
		QSet<int>( loop.constBegin(), loop.constEnd() ) );
	model->restoreState();
	model->dataChanged( QModelIndex( iShape ), QModelIndex( iShape ) );
}

//! Connect two rim loops with a band of triangles (Blender's Bridge Edge Loops). Handles unequal vertex counts
//! via an arc-length zip; cuts insert interpolated rings (equal-count loops only — weights/UVs lerp per pair).
static QString tlBridgeApply( NifModel * model, const QModelIndex & iShape,
	const TlLoop & loopA, const TlLoop & loopB, int cuts, int twist, bool flipNormals )
{
	QModelIndex iVD = model->getIndex( iShape, "Vertex Data" );
	QModelIndex iTris = model->getIndex( iShape, "Triangles" );
	if ( !iVD.isValid() || !iTris.isValid() )
		return QString();
	auto readPos = [&]( int v ) {
		return model->get<Vector3>( model->getIndex( iVD, v ), "Vertex" );
	};

	// A in SURFACE order (the band is a wall like extrude's: edge a->b of the
	// surface pairs with the far ring); B aligned to follow A spatially.
	QVector<int> A = loopA.verts;
	std::reverse( A.begin(), A.end() );
	QVector<int> B = loopB.verts;
	const bool closed = loopA.closed;	// caller guarantees both match

	if ( closed && !B.isEmpty() ) {
		// start B at its vertex nearest to A's start (+ twist)
		int best = 0;
		float bestD = 1.0e30f;
		const Vector3 a0 = readPos( A.first() );
		for ( int j = 0; j < B.size(); j++ ) {
			const float d = ( readPos( B.at( j ) ) - a0 ).squaredLength();
			if ( d < bestD ) {
				bestD = d;
				best = j;
			}
		}
		const int off = ( ( best + twist ) % B.size() + B.size() ) % B.size();
		QVector<int> rot;
		rot.reserve( B.size() );
		for ( int j = 0; j < B.size(); j++ )
			rot.append( B.at( ( off + j ) % B.size() ) );
		B = rot;
	}
	// direction: sample a few fractional positions and keep the orientation
	// with the smaller total distance
	auto sampleDist = [&]( const QVector<int> & bb ) {
		float sum = 0.0f;
		for ( float s : { 0.0f, 0.25f, 0.5f, 0.75f } ) {
			const int ia = int( s * ( A.size() - 1 ) + 0.5f );
			const int ib = int( s * ( bb.size() - 1 ) + 0.5f );
			sum += ( readPos( A.at( ia ) ) - readPos( bb.at( ib ) ) ).squaredLength();
		}
		return sum;
	};
	{
		QVector<int> rev = B;
		std::reverse( rev.begin(), rev.end() );
		if ( closed && rev.size() > 1 ) {
			// keep the same start vertex after reversing a ring
			rev.prepend( rev.takeLast() );
		}
		if ( sampleDist( rev ) < sampleDist( B ) )
			B = rev;
	}

	const int nA = A.size(), nB = B.size();
	QString note;
	if ( cuts > 0 && nA != nB ) {
		note = GLView::tr( " (cuts need equal loop lengths: %1 vs %2)" ).arg( nA ).arg( nB );
		cuts = 0;
	}
	const int oldNV = model->get<int>( iShape, "Num Vertices" );
	if ( cuts > 0 && oldNV + cuts * nA > 0xFFFF ) {
		cuts = std::max( 0, ( 0xFFFF - oldNV ) / std::max( nA, 1 ) );
		note = GLView::tr( " (cuts clamped by the 65,535-vertex limit)" );
	}

	model->setState( BaseModel::Processing );
	const int oldNT = model->get<int>( iShape, "Num Triangles" );
	const int dataSize = model->get<int>( iShape, "Data Size" );
	const int stride = ( oldNV > 0 ) ? ( dataSize - oldNT * 6 ) / oldNV : 0;

	// interpolated rings for the cuts (equal counts guaranteed here)
	QVector<QVector<int>> rings;
	rings.append( A );
	if ( cuts > 0 ) {
		model->set<int>( iShape, "Num Vertices", oldNV + cuts * nA );
		model->updateArraySize( iVD );
		int nv = oldNV;
		for ( int r = 1; r <= cuts; r++ ) {
			const float t = float( r ) / float( cuts + 1 );
			QVector<int> ring( nA );
			for ( int i = 0; i < nA; i++ ) {
				tlWriteLerpVertex( model, iShape, nv, A.at( i ), B.at( i ), t );
				ring[i] = nv++;
			}
			rings.append( ring );
		}
	}
	rings.append( B );

	// band triangles between consecutive rings
	QVector<Triangle> band;
	for ( int r = 0; r + 1 < rings.size(); r++ ) {
		const QVector<int> & bot = rings.at( r );
		const QVector<int> & top = rings.at( r + 1 );
		if ( bot.size() == top.size() ) {
			// equal counts: one quad (a,b,b') + (a,b',a') per edge
			const int n = bot.size();
			const int segs = closed ? n : n - 1;
			for ( int i = 0; i < segs; i++ ) {
				const quint16 a = quint16( bot.at( i ) );
				const quint16 b = quint16( bot.at( ( i + 1 ) % n ) );
				const quint16 a2 = quint16( top.at( i ) );
				const quint16 b2 = quint16( top.at( ( i + 1 ) % n ) );
				band.append( Triangle( a, b, b2 ) );
				band.append( Triangle( a, b2, a2 ) );
			}
		} else {
			// unequal: zip by normalized arc length
			auto params = [&]( const QVector<int> & loop ) {
				QVector<float> p( loop.size() + ( closed ? 1 : 0 ), 0.0f );
				float total = 0.0f;
				for ( int i = 1; i < p.size(); i++ ) {
					total += ( readPos( loop.at( i % loop.size() ) )
						- readPos( loop.at( i - 1 ) ) ).length();
					p[i] = total;
				}
				if ( total > 1.0e-9f )
					for ( float & v : p )
						v /= total;
				return p;
			};
			const QVector<float> pa = params( bot );
			const QVector<float> pb = params( top );
			const int endA = closed ? bot.size() : bot.size() - 1;
			const int endB = closed ? top.size() : top.size() - 1;
			int i = 0, j = 0;
			while ( i < endA || j < endB ) {
				bool advanceA;
				if ( i >= endA )
					advanceA = false;
				else if ( j >= endB )
					advanceA = true;
				else
					advanceA = ( pa.at( i + 1 ) <= pb.at( j + 1 ) );
				const quint16 ai = quint16( bot.at( i % bot.size() ) );
				const quint16 bj = quint16( top.at( j % top.size() ) );
				if ( advanceA ) {
					band.append( Triangle( ai, quint16( bot.at( ( i + 1 ) % bot.size() ) ), bj ) );
					i++;
				} else {
					band.append( Triangle( ai, quint16( top.at( ( j + 1 ) % top.size() ) ), bj ) );
					j++;
				}
			}
		}
	}
	if ( flipNormals )
		for ( Triangle & t : band )
			std::swap( t[1], t[2] );

	const int newNV = model->get<int>( iShape, "Num Vertices" );
	model->set<int>( iShape, "Num Triangles", oldNT + band.size() );
	model->updateArraySize( iTris );
	for ( int t = 0; t < band.size(); t++ )
		model->set<Triangle>( model->getIndex( iTris, oldNT + t ), band.at( t ) );
	if ( stride > 0 )
		model->set<int>( iShape, "Data Size",
			newNV * stride + ( oldNT + band.size() ) * 6 );

	QSet<int> touched;
	for ( const QVector<int> & ring : std::as_const( rings ) )
		for ( int v : ring )
			touched << v;
	tlRecalcNormalsSubset( model, iShape, touched );
	model->restoreState();
	model->dataChanged( QModelIndex( iShape ), QModelIndex( iShape ) );
	return note;
}

void GLView::smartConnect()
{
	if ( !model || !editMode || pickedElems.isEmpty() ) {
		emit gizmoStatus( tr( "Fill/Bridge needs a rim selection in edit mode" ) );
		return;
	}
	if ( gizmoMode != 0 )
		return;
	const int sb = pickedElems.first().shapeBlock;
	for ( const PickedElement & pe : std::as_const( pickedElems ) ) {
		if ( pe.shapeBlock != sb ) {
			emit gizmoStatus( tr( "Fill/Bridge works on one mesh at a time (Join first)" ) );
			return;
		}
	}
	QModelIndex iShape = model->getBlockIndex( sb );
	if ( !model->blockInherits( iShape, "BSTriShape" ) ) {
		emit gizmoStatus( tr( "Fill/Bridge is supported on FO4 (BSTriShape) meshes only" ) );
		return;
	}
	const QSet<int> sv = pickedVertexRefs().value( sb );
	QVector<QPair<int, int>> sedges;
	for ( const PickedElement & pe : std::as_const( pickedElems ) )
		if ( pe.type == 2 && pe.e0 != pe.e1 )
			sedges.append( { pe.e0, pe.e1 } );

	QVector<TlLoop> loops;
	QString err;
	if ( !tlExtractLoops( model, iShape, sv, sedges, loops, err ) ) {
		emit gizmoStatus( err );
		return;
	}
	const QVector<PickedElement> seed = pickedElems;
	const QPersistentModelIndex pShape( iShape );

	if ( loops.size() == 1 && loops.first().closed && loops.first().verts.size() >= 3 ) {
		// ---- Fill ----
		const QVector<int> loop = loops.first().verts;
		const QSet<int> touched( loop.constBegin(), loop.constEnd() );
		if ( model->undoStack ) {
			const int base = model->undoStack->index();
			model->undoStack->push( new TlMeshGrowCommand( model, iShape, touched, tr( "Fill" ),
				[this, pShape, loop]() { tlFillApply( model, QModelIndex( pShape ), loop, false ); } ) );
			modelChanged();
			emit gizmoStatus( tr( "Filled the hole with %1 triangle(s)" ).arg( loop.size() - 2 ) );
			lastOpExRerun = [this, sb, sv, sedges, pShape]( const QVector<TlOpParam> & ps ) {
				QModelIndex iS( pShape );
				QVector<TlLoop> l2;
				QString e2;
				if ( !iS.isValid() || !tlExtractLoops( model, iS, sv, sedges, l2, e2 )
					|| l2.size() != 1 || !l2.first().closed )
					return;
				const QVector<int> lv = l2.first().verts;
				const QSet<int> t2( lv.constBegin(), lv.constEnd() );
				const bool flip = ( ps.value( 0 ).value != 0.0 );
				model->undoStack->push( new TlMeshGrowCommand( model, iS, t2, tr( "Fill" ),
					[this, pShape, lv, flip]() { tlFillApply( model, QModelIndex( pShape ), lv, flip ); } ) );
				modelChanged();
			};
			QVector<TlOpParam> ps( 1 );
			ps[0].label = tr( "Flip Normals" );
			ps[0].type = TlOpParam::Bool;
			ps[0].value = 0.0;
			armOperatorPanelEx( tr( "Fill" ), ps, model->undoStack->index() - base, seed );
		}
	} else if ( loops.size() == 2 ) {
		// ---- Bridge Edge Loops ----
		if ( loops.at( 0 ).closed != loops.at( 1 ).closed ) {
			emit gizmoStatus( tr( "Bridge: the two rims must both be closed rings or both open runs" ) );
			return;
		}
		const TlLoop la = loops.at( 0 ), lb = loops.at( 1 );
		QSet<int> touched;
		for ( int v : la.verts ) touched << v;
		for ( int v : lb.verts ) touched << v;
		if ( model->undoStack ) {
			const int base = model->undoStack->index();
			model->undoStack->push( new TlMeshGrowCommand( model, iShape, touched, tr( "Bridge Edge Loops" ),
				[this, pShape, la, lb]() { tlBridgeApply( model, QModelIndex( pShape ), la, lb, 0, 0, false ); } ) );
			modelChanged();
			emit gizmoStatus( tr( "Bridged the loops (%1 + %2 rim verts)" )
				.arg( la.verts.size() ).arg( lb.verts.size() ) );
			lastOpExRerun = [this, sb, sv, sedges, pShape]( const QVector<TlOpParam> & ps ) {
				QModelIndex iS( pShape );
				QVector<TlLoop> l2;
				QString e2;
				if ( !iS.isValid() || !tlExtractLoops( model, iS, sv, sedges, l2, e2 )
					|| l2.size() != 2 || l2.at( 0 ).closed != l2.at( 1 ).closed )
					return;
				const int cuts = std::clamp( int( ps.value( 0 ).value + 0.5 ), 0, 64 );
				const int twist = int( ps.value( 1 ).value );
				const bool flip = ( ps.value( 2 ).value != 0.0 );
				QSet<int> t2;
				for ( int v : l2.at( 0 ).verts ) t2 << v;
				for ( int v : l2.at( 1 ).verts ) t2 << v;
				const TlLoop a2 = l2.at( 0 ), b2 = l2.at( 1 );
				model->undoStack->push( new TlMeshGrowCommand( model, iS, t2, tr( "Bridge Edge Loops" ),
					[this, pShape, a2, b2, cuts, twist, flip]() {
						tlBridgeApply( model, QModelIndex( pShape ), a2, b2, cuts, twist, flip );
					} ) );
				modelChanged();
			};
			QVector<TlOpParam> ps( 3 );
			ps[0].label = tr( "Number of Cuts" );
			ps[0].type = TlOpParam::Int;
			ps[0].value = 0.0;
			ps[0].mn = 0.0;
			ps[0].mx = 64.0;
			ps[0].step = 1.0;
			ps[1].label = tr( "Twist" );
			ps[1].type = TlOpParam::Int;
			ps[1].value = 0.0;
			ps[1].mn = -64.0;
			ps[1].mx = 64.0;
			ps[1].step = 1.0;
			ps[2].label = tr( "Flip Normals" );
			ps[2].type = TlOpParam::Bool;
			ps[2].value = 0.0;
			armOperatorPanelEx( tr( "Bridge Edge Loops" ), ps, model->undoStack->index() - base, seed );
		}
	} else {
		emit gizmoStatus( tr( "Fill/Bridge: select ONE closed rim (fill) or TWO rims (bridge) — found %1 loop(s)" )
			.arg( loops.size() ) );
	}
}

// ---------------------------------------------------------------------------
// Edge Slide (Shift+V) / Smooth / Flip & Recalc Normals — value-level ops

//! Push position writes as ChangeValueCommands merged into one transaction
//! (the gizmo-commit pattern): instant in-place undo, no snapshot.
static void tlPushPositionCommands( NifModel * model, const QModelIndex & iShape,
	const QVector<QPair<int, Vector3>> & targets )
{
	if ( !model || !model->undoStack )
		return;
	TlCommandBatch batch( model );
	batch.touch( model->getBlockNumber( iShape ) );
	TlVertexFieldCache fieldCache;
	for ( const auto & tg : targets ) {
		QModelIndex vIdx = tlVertexValueIndex( model, iShape, tg.first, fieldCache );
		const NifItem * item = vIdx.isValid()
			? static_cast<const NifItem *>( vIdx.internalPointer() ) : nullptr;
		if ( !item )
			continue;
		NifValue oldVal = item->value();
		NifValue newVal = oldVal;
		if ( item->hasValueType( NifValue::tHalfVector3 ) )
			newVal.set<HalfVector3>( HalfVector3( tg.second ), model, item );
		else
			newVal.set<Vector3>( tg.second, model, item );
		if ( !( oldVal == newVal ) )
			model->undoStack->push( new ChangeValueCommand( vIdx, oldVal, newVal,
				GLView::tr( "Vertex" ), model ) );
	}
}

//! Shared front matter of the single-shape vertex operators: validates the
//! selection and returns the shape block + its selected verts.
bool GLView::vertexOpTarget( int & sb, QSet<int> & sv, const char * opName )
{
	if ( !model || !editMode || pickedElems.isEmpty() ) {
		emit gizmoStatus( tr( "%1 needs a selection in edit mode" ).arg( QLatin1String( opName ) ) );
		return false;
	}
	if ( gizmoMode != 0 )
		return false;
	sb = pickedElems.first().shapeBlock;
	for ( const PickedElement & pe : std::as_const( pickedElems ) ) {
		if ( pe.shapeBlock != sb ) {
			emit gizmoStatus( tr( "%1 works on one mesh at a time" ).arg( QLatin1String( opName ) ) );
			return false;
		}
	}
	QModelIndex iShape = model->getBlockIndex( sb );
	if ( !model->blockInherits( iShape, "BSTriShape" ) ) {
		emit gizmoStatus( tr( "%1 is supported on FO4 (BSTriShape) meshes only" ).arg( QLatin1String( opName ) ) );
		return false;
	}
	sv = pickedVertexRefs().value( sb );
	if ( sv.isEmpty() ) {
		emit gizmoStatus( tr( "%1: no vertices in the selection" ).arg( QLatin1String( opName ) ) );
		return false;
	}
	return true;
}

void GLView::edgeSlide()
{
	int sb = -1;
	QSet<int> sv;
	if ( !vertexOpTarget( sb, sv, "Edge Slide" ) )
		return;
	QModelIndex iShape = model->getBlockIndex( sb );
	QModelIndex iVD = model->getIndex( iShape, "Vertex Data" );
	QModelIndex iTris = model->getIndex( iShape, "Triangles" );
	const int numTris = model->get<int>( iShape, "Num Triangles" );

	// unselected neighbors per selected vert
	QHash<int, QSet<int>> nbr;
	for ( int t = 0; t < numTris; t++ ) {
		Triangle tri = model->get<Triangle>( model->getIndex( iTris, t ) );
		if ( tri[0] == tri[1] || tri[1] == tri[2] || tri[0] == tri[2] )
			continue;
		for ( int e = 0; e < 3; e++ ) {
			const int a = tri[e], b = tri[( e + 1 ) % 3];
			if ( sv.contains( a ) && !sv.contains( b ) )
				nbr[a] << b;
			if ( sv.contains( b ) && !sv.contains( a ) )
				nbr[b] << a;
		}
	}
	auto readPos = [&]( int v ) {
		return model->get<Vector3>( model->getIndex( iVD, v ), "Vertex" );
	};
	// per vert: the two most-opposite unselected neighbors; a global reference
	// direction keeps the positive side consistent across the loop
	struct Slide { int v; Vector3 orig, plus, minus; };
	QVector<Slide> slides;
	Vector3 ref;
	for ( int v : std::as_const( sv ) ) {
		const QSet<int> & cands = nbr.value( v );
		if ( cands.isEmpty() )
			continue;
		const Vector3 p = readPos( v );
		int u1 = -1, u2 = -1;
		float worst = 2.0f;
		if ( cands.size() == 1 ) {
			u1 = *cands.constBegin();
		} else {
			for ( int a : cands )
				for ( int b : cands ) {
					if ( a >= b )
						continue;
					Vector3 da = readPos( a ) - p, db = readPos( b ) - p;
					da.normalize();
					db.normalize();
					const float d = Vector3::dotproduct( da, db );
					if ( d < worst ) {
						worst = d;
						u1 = a;
						u2 = b;
					}
				}
		}
		if ( u1 < 0 )
			continue;
		Vector3 d1 = readPos( u1 ) - p;
		if ( ref.squaredLength() < 1.0e-12f )
			ref = d1;
		if ( u2 >= 0 && Vector3::dotproduct( readPos( u2 ) - p, ref )
			> Vector3::dotproduct( d1, ref ) )
			std::swap( u1, u2 );
		Slide s;
		s.v = v;
		s.orig = p;
		s.plus = readPos( u1 );
		s.minus = ( u2 >= 0 ) ? readPos( u2 ) : p;
		slides.append( s );
	}
	if ( slides.isEmpty() ) {
		emit gizmoStatus( tr( "Edge Slide: the selection has no unselected neighbors to slide along" ) );
		return;
	}

	const QPersistentModelIndex pShape( iShape );
	QSet<int> touched = sv;
	for ( auto it = nbr.constBegin(); it != nbr.constEnd(); ++it )
		for ( int n : it.value() )
			touched << n;
	auto applySlide = [this, pShape, slides, touched]( float f ) {
		QModelIndex iS( pShape );
		if ( !iS.isValid() )
			return;
		ChangeValueCommand::createTransaction();
		QVector<QPair<int, Vector3>> targets;
		targets.reserve( slides.size() );
		for ( const Slide & s : slides ) {
			const Vector3 to = ( f >= 0.0f ) ? s.plus : s.minus;
			targets.append( { s.v, s.orig + ( to - s.orig ) * std::min( std::fabs( f ), 1.0f ) } );
		}
		tlPushPositionCommands( model, iS, targets );
		tlPushNormalCommands( model, iS, touched );
		modelChanged();
	};
	// factor 0 = armed at rest; scrub the panel to slide (the redo panel is
	// the modal here — same philosophy as the other operator panels)
	lastOpExRerun = [applySlide]( const QVector<TlOpParam> & ps ) {
		applySlide( float( ps.value( 0 ).value ) );
	};
	QVector<TlOpParam> ps( 1 );
	ps[0].label = tr( "Factor" );
	ps[0].type = TlOpParam::Float;
	ps[0].value = 0.0;
	ps[0].mn = -1.0;
	ps[0].mx = 1.0;
	ps[0].step = 0.02;
	ps[0].decimals = 3;
	armOperatorPanelEx( tr( "Edge Slide" ), ps, 0, pickedElems );
	emit gizmoStatus( tr( "Edge Slide armed: scrub Factor in the panel (%1 vert(s))" ).arg( slides.size() ) );
}

void GLView::smoothVertices()
{
	int sb = -1;
	QSet<int> sv;
	if ( !vertexOpTarget( sb, sv, "Smooth" ) )
		return;
	QModelIndex iShape = model->getBlockIndex( sb );
	QModelIndex iVD = model->getIndex( iShape, "Vertex Data" );
	QModelIndex iTris = model->getIndex( iShape, "Triangles" );
	const int numTris = model->get<int>( iShape, "Num Triangles" );
	const int numVerts = model->get<int>( iShape, "Num Vertices" );

	// adjacency + mesh boundary verts (kept fixed, Blender-style)
	QHash<int, QSet<int>> nbr;
	QHash<quint64, int> edgeUse;
	auto ekey = []( int a, int b ) {
		if ( a > b ) std::swap( a, b );
		return ( quint64( quint32( a ) ) << 32 ) | quint32( b );
	};
	for ( int t = 0; t < numTris; t++ ) {
		Triangle tri = model->get<Triangle>( model->getIndex( iTris, t ) );
		if ( tri[0] == tri[1] || tri[1] == tri[2] || tri[0] == tri[2] )
			continue;
		for ( int e = 0; e < 3; e++ ) {
			const int a = tri[e], b = tri[( e + 1 ) % 3];
			nbr[a] << b;
			nbr[b] << a;
			edgeUse[ekey( a, b )]++;
		}
	}
	QSet<int> boundary;
	for ( auto it = edgeUse.constBegin(); it != edgeUse.constEnd(); ++it )
		if ( it.value() == 1 ) {
			boundary << int( it.key() >> 32 );
			boundary << int( it.key() & 0xFFFFFFFFu );
		}
	QVector<Vector3> pos( numVerts );
	for ( int i = 0; i < numVerts; i++ )
		pos[i] = model->get<Vector3>( model->getIndex( iVD, i ), "Vertex" );

	const QPersistentModelIndex pShape( iShape );
	auto applySmooth = [this, pShape, sv, nbr, boundary, pos]( float factor, int iterations ) {
		QModelIndex iS( pShape );
		if ( !iS.isValid() )
			return;
		QVector<Vector3> work = pos;
		iterations = std::clamp( iterations, 1, 50 );
		factor = std::clamp( factor, 0.0f, 1.0f );
		for ( int pass = 0; pass < iterations; pass++ ) {
			QVector<Vector3> next = work;
			for ( int v : sv ) {
				if ( boundary.contains( v ) )
					continue;
				const QSet<int> & ns = nbr.value( v );
				if ( ns.isEmpty() )
					continue;
				Vector3 avg;
				for ( int n : ns )
					avg += work.at( n );
				avg /= float( ns.size() );
				next[v] = work.at( v ) + ( avg - work.at( v ) ) * factor;
			}
			work.swap( next );
		}
		ChangeValueCommand::createTransaction();
		QVector<QPair<int, Vector3>> targets;
		for ( int v : sv )
			if ( !boundary.contains( v ) )
				targets.append( { v, work.at( v ) } );
		tlPushPositionCommands( model, iS, targets );
		QSet<int> touched = sv;
		for ( int v : sv )
			for ( int n : nbr.value( v ) )
				touched << n;
		tlPushNormalCommands( model, iS, touched );
		modelChanged();
	};
	applySmooth( 0.5f, 1 );
	lastOpExRerun = [applySmooth]( const QVector<TlOpParam> & ps ) {
		applySmooth( float( ps.value( 0 ).value ), int( ps.value( 1 ).value + 0.5 ) );
	};
	QVector<TlOpParam> ps( 2 );
	ps[0].label = tr( "Factor" );
	ps[0].type = TlOpParam::Float;
	ps[0].value = 0.5;
	ps[0].mn = 0.0;
	ps[0].mx = 1.0;
	ps[0].step = 0.05;
	ps[0].decimals = 3;
	ps[1].label = tr( "Iterations" );
	ps[1].type = TlOpParam::Int;
	ps[1].value = 1.0;
	ps[1].mn = 1.0;
	ps[1].mx = 50.0;
	ps[1].step = 1.0;
	armOperatorPanelEx( tr( "Smooth Vertices" ), ps, 1, pickedElems );
	emit gizmoStatus( tr( "Smoothed %1 vert(s)" ).arg( sv.size() ) );
}

void GLView::flipSelectedFaces()
{
	int sb = -1;
	QSet<int> sv;
	if ( !vertexOpTarget( sb, sv, "Flip Normals" ) )
		return;
	QModelIndex iShape = model->getBlockIndex( sb );
	QModelIndex iTris = model->getIndex( iShape, "Triangles" );
	const int numTris = model->get<int>( iShape, "Num Triangles" );
	QSet<int> faces;
	for ( const PickedElement & pe : std::as_const( pickedElems ) )
		if ( pe.type == 3 && pe.e0 >= 0 && pe.e0 < numTris )
			faces << pe.e0;
	for ( int t = 0; t < numTris; t++ ) {
		Triangle tri = model->get<Triangle>( model->getIndex( iTris, t ) );
		if ( tri[0] == tri[1] || tri[1] == tri[2] || tri[0] == tri[2] )
			continue;
		if ( sv.contains( tri[0] ) && sv.contains( tri[1] ) && sv.contains( tri[2] ) )
			faces << t;
	}
	if ( faces.isEmpty() ) {
		emit gizmoStatus( tr( "Flip Normals: select whole faces" ) );
		return;
	}
	ChangeValueCommand::createTransaction();
	QSet<int> touched;
	{
		TlCommandBatch batch( model );
		batch.touch( model->getBlockNumber( iShape ) );
		for ( int t : std::as_const( faces ) ) {
			// ValueCol: a command on the name column renames and writes nothing
			QModelIndex tIdx = model->getIndex( iTris, t );
			tIdx = tIdx.sibling( tIdx.row(), NifModel::ValueCol );
			const NifItem * item = tIdx.isValid()
				? static_cast<const NifItem *>( tIdx.internalPointer() ) : nullptr;
			if ( !item )
				continue;
			Triangle tri = model->get<Triangle>( tIdx );
			touched << tri[0] << tri[1] << tri[2];
			std::swap( tri[1], tri[2] );
			NifValue oldVal = item->value();
			NifValue newVal = oldVal;
			newVal.set<Triangle>( tri, model, item );
			if ( !( oldVal == newVal ) )
				model->undoStack->push( new ChangeValueCommand( tIdx, oldVal, newVal, tr( "Triangle" ), model ) );
		}
	}
	tlPushNormalCommands( model, iShape, touched );
	modelChanged();
	emit gizmoStatus( tr( "Flipped %1 face(s)" ).arg( faces.size() ) );
}

// Ctrl+N / Shift+Ctrl+N — Recalculate Outside / Inside, as Blender means it.
void GLView::recalcNormalsSelection( bool inside, bool armPanel )
{
	int sb = -1;
	QSet<int> sv;
	const char * opName = inside ? "Recalculate Inside" : "Recalculate Outside";
	if ( !vertexOpTarget( sb, sv, opName ) )
		return;
	const QVector<PickedElement> seed = pickedElems;
	const int undoBase = model->undoStack ? model->undoStack->index() : 0;

	QModelIndex iShape = model->getBlockIndex( sb );
	QModelIndex iTris = model->getIndex( iShape, "Triangles" );
	QModelIndex iVD = model->getIndex( iShape, "Vertex Data" );
	if ( !iTris.isValid() || !iVD.isValid() )
		return;
	const int numTris = model->get<int>( iShape, "Num Triangles" );
	const int numVerts = model->get<int>( iShape, "Num Vertices" );

	QVector<Triangle> tris( numTris );
	for ( int t = 0; t < numTris; t++ )
		tris[t] = model->get<Triangle>( model->getIndex( iTris, t ) );
	QVector<Vector3> pos( numVerts );
	for ( int v = 0; v < numVerts; v++ )
		pos[v] = model->get<Vector3>( model->getIndex( iVD, v ), "Vertex" );

	auto degenerate = [&tris]( int t ) {
		const Triangle & x = tris.at( t );
		return x[0] == x[1] || x[1] == x[2] || x[0] == x[2];
	};

	// The selection, read the way Flip reads it: explicit face picks, plus any
	// face all of whose corners are selected.
	QSet<int> faces;
	for ( const PickedElement & pe : std::as_const( pickedElems ) )
		if ( pe.type == 3 && pe.e0 >= 0 && pe.e0 < numTris && !degenerate( pe.e0 ) )
			faces << pe.e0;
	for ( int t = 0; t < numTris; t++ ) {
		if ( degenerate( t ) )
			continue;
		const Triangle & tri = tris.at( t );
		if ( sv.contains( tri[0] ) && sv.contains( tri[1] ) && sv.contains( tri[2] ) )
			faces << t;
	}
	if ( faces.isEmpty() ) {
		emit gizmoStatus( tr( "%1: select whole faces" ).arg( QLatin1String( opName ) ) );
		return;
	}

	// --- 1. consistency: flood fill across shared edges ---------------------
	auto ekey = []( int a, int b ) {
		if ( a > b ) std::swap( a, b );
		return ( quint64( quint32( a ) ) << 32 ) | quint32( b );
	};
	QHash<quint64, QVector<int>> edgeFaces;
	for ( int t : std::as_const( faces ) )
		for ( int e = 0; e < 3; e++ )
			edgeFaces[ekey( tris[t][e], tris[t][( e + 1 ) % 3] )].append( t );

	QHash<int, bool> flipped;			// face -> its winding has to invert
	QHash<int, int> islandOf;
	QVector<QVector<int>> islands;
	for ( int t : std::as_const( faces ) ) {
		if ( islandOf.contains( t ) )
			continue;
		const int id = islands.size();
		islands.append( QVector<int>() );
		QVector<int> queue{ t };
		islandOf.insert( t, id );
		flipped.insert( t, false );
		while ( !queue.isEmpty() ) {
			const int f = queue.takeLast();
			islands[id].append( f );
			Triangle cur = tris.at( f );			// as it will be wound
			if ( flipped.value( f ) )
				std::swap( cur[1], cur[2] );
			for ( int e = 0; e < 3; e++ ) {
				const int a = cur[e], b = cur[( e + 1 ) % 3];
				for ( int g : edgeFaces.value( ekey( a, b ) ) ) {
					if ( g == f || islandOf.contains( g ) )
						continue;
					// a neighbour that traverses this edge the SAME way is wound
					// against us, and has to turn over
					const Triangle & other = tris.at( g );
					bool sameDir = false;
					for ( int oe = 0; oe < 3 && !sameDir; oe++ )
						sameDir = ( other[oe] == a && other[( oe + 1 ) % 3] == b );
					islandOf.insert( g, id );
					flipped.insert( g, sameDir );
					queue.append( g );
				}
			}
		}
	}

	// --- 2. which way is out ------------------------------------------------
	Vector3 meshCentre;
	for ( const Vector3 & p : std::as_const( pos ) )
		meshCentre += p;
	if ( numVerts > 0 )
		meshCentre /= float( numVerts );

	int turnedIslands = 0;
	for ( const QVector<int> & isl : std::as_const( islands ) ) {
		Vector3 centre;
		int corners = 0;
		for ( int f : isl )
			for ( int c = 0; c < 3; c++ ) {
				centre += pos.at( tris.at( f )[c] );
				corners++;
			}
		if ( corners > 0 )
			centre /= float( corners );

		double vol = 0.0;
		Vector3 areaNormal;
		for ( int f : isl ) {
			Triangle tri = tris.at( f );
			if ( flipped.value( f ) )
				std::swap( tri[1], tri[2] );
			const Vector3 a = pos.at( tri[0] ) - centre;
			const Vector3 b = pos.at( tri[1] ) - centre;
			const Vector3 c = pos.at( tri[2] ) - centre;
			vol += double( Vector3::dotproduct( a, Vector3::crossproduct( b, c ) ) ) / 6.0;
			areaNormal += Vector3::crossproduct( pos.at( tri[1] ) - pos.at( tri[0] ),
												 pos.at( tri[2] ) - pos.at( tri[0] ) );
		}

		const bool pointsOut = ( std::fabs( vol ) > 1.0e-4 )
			? ( vol > 0.0 )
			: ( Vector3::dotproduct( areaNormal, centre - meshCentre ) >= 0.0f );
		if ( pointsOut == inside ) {
			turnedIslands++;
			for ( int f : isl )
				flipped[f] = !flipped.value( f );
		}
	}

	// --- write ---------------------------------------------------------------
	ChangeValueCommand::createTransaction();
	QSet<int> touched;
	int changed = 0;
	{
		TlCommandBatch batch( model );
		batch.touch( model->getBlockNumber( iShape ) );
		for ( int t : std::as_const( faces ) ) {
			for ( int c = 0; c < 3; c++ )
				touched << tris.at( t )[c];
			if ( !flipped.value( t ) )
				continue;
			QModelIndex tIdx = model->getIndex( iTris, t );
			tIdx = tIdx.sibling( tIdx.row(), NifModel::ValueCol );
			const NifItem * item = tIdx.isValid()
				? static_cast<const NifItem *>( tIdx.internalPointer() ) : nullptr;
			if ( !item )
				continue;
			Triangle tri = tris.at( t );
			std::swap( tri[1], tri[2] );
			NifValue oldVal = item->value();
			NifValue newVal = oldVal;
			newVal.set<Triangle>( tri, model, item );
			if ( oldVal == newVal )
				continue;
			model->undoStack->push( new ChangeValueCommand( tIdx, oldVal, newVal, tr( "Triangle" ), model ) );
			changed++;
		}
	}
	// after the winding, not before: the vertex normals are derived from it
	tlPushNormalCommands( model, iShape, touched );
	modelChanged();

	emit gizmoStatus( tr( "%1: %2 face(s) in %3 island(s), %4 turned over" )
		.arg( QLatin1String( opName ) ).arg( faces.size() )
		.arg( islands.size() ).arg( changed ) );
	Q_UNUSED( turnedIslands );

	if ( armPanel && model->undoStack ) {
		// Blender's adjust-last-operation panel: one checkbox, as in Blender
		lastOpExRerun = [this]( const QVector<TlOpParam> & ps ) {
			recalcNormalsSelection( ps.value( 0 ).value > 0.5, false );
		};
		QVector<TlOpParam> ps( 1 );
		ps[0].label = tr( "Inside" );
		ps[0].type = TlOpParam::Bool;
		ps[0].value = inside ? 1.0 : 0.0;
		armOperatorPanelEx( tr( "Recalculate Normals" ), ps,
			model->undoStack->index() - undoBase, seed );
	}
	update();
}

// Alt+N — the Normals menu, in Blender's order:
// Two of Blender's entries are deliberately absent.
void GLView::showNormalsMenu()
{
	if ( !editMode || pickedElems.isEmpty() ) {
		emit gizmoStatus( tr( "Normals needs a selection in edit mode" ) );
		return;
	}
	AutoCloseMenu m;
	m.addSection( tr( "Normals" ) );
	QAction * aFlip = m.addAction( tr( "Flip" ) );
	QAction * aOut = m.addAction( tr( "Recalculate Outside" ) );
	QAction * aIn = m.addAction( tr( "Recalculate Inside" ) );
	m.addSeparator();
	QAction * aFromFaces = m.addAction( tr( "Set from Faces" ) );
	QAction * aTarget = m.addAction( tr( "Point to Target" ) );
	QAction * aAway = m.addAction( tr( "Point Away from Target" ) );
	QAction * aMerge = m.addAction( tr( "Merge" ) );
	QMenu * avg = m.addMenu( tr( "Average" ) );
	QAction * aAvgArea = avg->addAction( tr( "Face Area" ) );
	QAction * aAvgAngle = avg->addAction( tr( "Corner Angle" ) );
	m.addSeparator();
	QAction * aCopy = m.addAction( tr( "Copy Vector" ) );
	QAction * aPaste = m.addAction( tr( "Paste Vector" ) );
	aPaste->setEnabled( normalClipboardValid );
	QAction * aSmooth = m.addAction( tr( "Smooth Vectors" ) );
	QAction * aReset = m.addAction( tr( "Reset Vectors" ) );

	QAction * r = m.exec( QCursor::pos() );
	if ( r == aFlip )              flipSelectedFaces();
	else if ( r == aOut )          recalcNormalsSelection( false );
	else if ( r == aIn )           recalcNormalsSelection( true );
	else if ( r == aFromFaces )    normalsSetFromFaces();
	else if ( r == aTarget )       normalsPointToTarget( false );
	else if ( r == aAway )         normalsPointToTarget( true );
	else if ( r == aMerge )        normalsMergeCoincident();
	else if ( r == aAvgArea )      normalsAverage( 0 );
	else if ( r == aAvgAngle )     normalsAverage( 1 );
	else if ( r == aCopy )         normalsCopyVector();
	else if ( r == aPaste )        normalsPasteVector();
	else if ( r == aSmooth )       normalsSmoothVectors();
	else if ( r == aReset )        recalcSelectedNormals();
}

//! Write one normal per vertex through the undo stack:
//! Shared by every Normals-menu operator so they all land as one transaction, survive undo the same way, and
//! cannot disagree about how a normal reaches the file — which on a BSTriShape is a ByteVector3, not a Vector3.
static int tlWriteNormals( NifModel * model, const QModelIndex & iShape,
	const QHash<int, Vector3> & normals, const QString & opName )
{
	if ( !model || !model->undoStack || normals.isEmpty() )
		return 0;
	QModelIndex iVD = model->getIndex( iShape, "Vertex Data" );
	if ( !iVD.isValid() )
		return 0;
	int written = 0;
	TlCommandBatch batch( model );
	batch.touch( model->getBlockNumber( iShape ) );
	for ( auto it = normals.constBegin(); it != normals.constEnd(); ++it ) {
		Vector3 n = it.value();
		if ( n.squaredLength() < 1.0e-16f )
			continue;
		n.normalize();
		QModelIndex row = model->getIndex( iVD, it.key() );
		const NifItem * nItem = model->getItem( row, "Normal" );
		if ( !nItem )
			continue;
		QModelIndex nIdx = model->index( nItem->row(), NifModel::ValueCol, row );
		const NifItem * item = nIdx.isValid()
			? static_cast<const NifItem *>( nIdx.internalPointer() ) : nullptr;
		if ( !item )
			continue;
		NifValue oldVal = item->value();
		NifValue newVal = oldVal;
		newVal.set<ByteVector3>( n, model, item );
		if ( oldVal == newVal )
			continue;
		model->undoStack->push( new ChangeValueCommand( nIdx, oldVal, newVal, opName, model ) );
		written++;
	}
	return written;
}

//! The selected faces, their corner positions and the current triangle list —
//! the three things every Normals operator below starts by reading.
bool GLView::normalsOpContext( int & sb, QSet<int> & sv, QSet<int> & faces,
	QVector<Triangle> & tris, QVector<Vector3> & pos, const char * opName )
{
	if ( !vertexOpTarget( sb, sv, opName ) )
		return false;
	QModelIndex iShape = model->getBlockIndex( sb );
	QModelIndex iTris = model->getIndex( iShape, "Triangles" );
	QModelIndex iVD = model->getIndex( iShape, "Vertex Data" );
	if ( !iTris.isValid() || !iVD.isValid() )
		return false;
	const int numTris = model->get<int>( iShape, "Num Triangles" );
	const int numVerts = model->get<int>( iShape, "Num Vertices" );
	tris.resize( numTris );
	for ( int t = 0; t < numTris; t++ )
		tris[t] = model->get<Triangle>( model->getIndex( iTris, t ) );
	pos.resize( numVerts );
	for ( int v = 0; v < numVerts; v++ )
		pos[v] = model->get<Vector3>( model->getIndex( iVD, v ), "Vertex" );
	faces.clear();
	for ( const PickedElement & pe : std::as_const( pickedElems ) )
		if ( pe.type == 3 && pe.e0 >= 0 && pe.e0 < numTris )
			faces << pe.e0;
	for ( int t = 0; t < numTris; t++ ) {
		const Triangle & x = tris.at( t );
		if ( x[0] == x[1] || x[1] == x[2] || x[0] == x[2] )
			continue;
		if ( sv.contains( x[0] ) && sv.contains( x[1] ) && sv.contains( x[2] ) )
			faces << t;
	}
	return true;
}

void GLView::normalsSetFromFaces()
{
	int sb = -1;
	QSet<int> sv, faces;
	QVector<Triangle> tris;
	QVector<Vector3> pos;
	if ( !normalsOpContext( sb, sv, faces, tris, pos, "Set from Faces" ) )
		return;
	if ( faces.isEmpty() ) {
		emit gizmoStatus( tr( "Set from Faces: select whole faces" ) );
		return;
	}
	/* A NIF stores ONE normal per vertex, so a vertex shared by several selected
	 * faces can only end up with one of them. Blender splits the corner there;
	 * here the faces are averaged instead, which is the same answer whenever the
	 * corner is not shared and an honest one when it is. Rip (V) first if you
	 * want the hard edge.
	 */
	QHash<int, Vector3> acc;
	for ( int t : std::as_const( faces ) ) {
		const Triangle & x = tris.at( t );
		const Vector3 fn = Vector3::crossproduct( pos.at( x[1] ) - pos.at( x[0] ),
												  pos.at( x[2] ) - pos.at( x[0] ) );
		for ( int c = 0; c < 3; c++ )
			acc[x[c]] += fn;
	}
	ChangeValueCommand::createTransaction();
	const int n = tlWriteNormals( model, model->getBlockIndex( sb ), acc, tr( "Normal" ) );
	modelChanged();
	emit gizmoStatus( tr( "Set from Faces: %1 normal(s) from %2 face(s)" ).arg( n ).arg( faces.size() ) );
	update();
}

void GLView::normalsPointToTarget( bool invert )
{
	int sb = -1;
	QSet<int> sv, faces;
	QVector<Triangle> tris;
	QVector<Vector3> pos;
	const char * opName = invert ? "Point Away from Target" : "Point to Target";
	if ( !normalsOpContext( sb, sv, faces, tris, pos, opName ) )
		return;
	// the 3D cursor is in world space; the vertices are not. Same conversion the
	// snap and merge-at-cursor paths use, scale included.
	Node * shapeNode = shapeForBlock( sb );
	const Transform wt = shapeNode ? shapeRenderTrans( shapeNode ) : Transform();
	const float sc = ( wt.scale != 0.0f ) ? wt.scale : 1.0f;
	const Vector3 targetLocal = wt.rotation.inverted() * ( ( cursorPos - wt.translation ) * ( 1.0f / sc ) );
	QHash<int, Vector3> acc;
	for ( int v : std::as_const( sv ) ) {
		if ( v < 0 || v >= pos.size() )
			continue;
		Vector3 d = pos.at( v ) - targetLocal;		// away from the cursor
		if ( !invert )
			d = -d;									// ...towards it
		if ( d.squaredLength() > 1.0e-12f )
			acc.insert( v, d );
	}
	ChangeValueCommand::createTransaction();
	const int n = tlWriteNormals( model, model->getBlockIndex( sb ), acc, tr( "Normal" ) );
	modelChanged();
	emit gizmoStatus( tr( "%1: %2 normal(s)" ).arg( QLatin1String( opName ) ).arg( n ) );
	update();
}

void GLView::normalsMergeCoincident()
{
	int sb = -1;
	QSet<int> sv, faces;
	QVector<Triangle> tris;
	QVector<Vector3> pos;
	if ( !normalsOpContext( sb, sv, faces, tris, pos, "Merge Normals" ) )
		return;
	QModelIndex iShape = model->getBlockIndex( sb );
	QModelIndex iVD = model->getIndex( iShape, "Vertex Data" );

	// group the selected verts by position — a seam is two vertices in the same
	// place with different normals, which is exactly what shades as a crease
	QHash<quint64, QVector<int>> byPos;
	auto key = []( const Vector3 & p ) {
		auto q = []( float f ) { return qint64( std::llround( double( f ) * 1000.0 ) ); };
		return quint64( ( q( p[0] ) * 73856093 ) ^ ( q( p[1] ) * 19349663 ) ^ ( q( p[2] ) * 83492791 ) );
	};
	for ( int v : std::as_const( sv ) )
		if ( v >= 0 && v < pos.size() )
			byPos[key( pos.at( v ) )].append( v );

	QHash<int, Vector3> acc;
	int groups = 0;
	for ( auto it = byPos.constBegin(); it != byPos.constEnd(); ++it ) {
		if ( it.value().size() < 2 )
			continue;
		Vector3 sum;
		for ( int v : it.value() )
			sum += model->get<Vector3>( model->getIndex( iVD, v ), "Normal" );
		if ( sum.squaredLength() < 1.0e-16f )
			continue;
		groups++;
		for ( int v : it.value() )
			acc.insert( v, sum );
	}
	ChangeValueCommand::createTransaction();
	const int n = tlWriteNormals( model, iShape, acc, tr( "Normal" ) );
	modelChanged();
	emit gizmoStatus( groups > 0
		? tr( "Merge Normals: %1 vert(s) across %2 shared position(s)" ).arg( n ).arg( groups )
		: tr( "Merge Normals: no vertices share a position in the selection" ) );
	update();
}

void GLView::normalsAverage( int mode )
{
	int sb = -1;
	QSet<int> sv, faces;
	QVector<Triangle> tris;
	QVector<Vector3> pos;
	const char * opName = ( mode == 1 ) ? "Average Corner Angle" : "Average Face Area";
	if ( !normalsOpContext( sb, sv, faces, tris, pos, opName ) )
		return;
	// Face area vs corner angle is the whole difference between the two entries.
	QHash<int, Vector3> acc;
	for ( int v : std::as_const( sv ) )
		acc.insert( v, Vector3() );
	for ( int t = 0; t < tris.size(); t++ ) {
		const Triangle & x = tris.at( t );
		if ( x[0] == x[1] || x[1] == x[2] || x[0] == x[2] )
			continue;
		Vector3 fn = Vector3::crossproduct( pos.at( x[1] ) - pos.at( x[0] ),
											pos.at( x[2] ) - pos.at( x[0] ) );
		if ( mode == 1 && fn.squaredLength() > 1.0e-16f )
			fn.normalize();
		for ( int c = 0; c < 3; c++ ) {
			auto it = acc.find( x[c] );
			if ( it == acc.end() )
				continue;
			float w = 1.0f;
			if ( mode == 1 ) {
				Vector3 e1 = pos.at( x[( c + 1 ) % 3] ) - pos.at( x[c] );
				Vector3 e2 = pos.at( x[( c + 2 ) % 3] ) - pos.at( x[c] );
				if ( e1.squaredLength() > 1.0e-16f && e2.squaredLength() > 1.0e-16f ) {
					e1.normalize();
					e2.normalize();
					w = std::acos( std::clamp( Vector3::dotproduct( e1, e2 ), -1.0f, 1.0f ) );
				}
			}
			it.value() += fn * w;
		}
	}
	ChangeValueCommand::createTransaction();
	const int n = tlWriteNormals( model, model->getBlockIndex( sb ), acc, tr( "Normal" ) );
	modelChanged();
	emit gizmoStatus( tr( "%1: %2 normal(s)" ).arg( QLatin1String( opName ) ).arg( n ) );
	update();
}

void GLView::normalsCopyVector()
{
	int sb = -1;
	QSet<int> sv;
	if ( !vertexOpTarget( sb, sv, "Copy Vector" ) )
		return;
	// the ACTIVE element, as Blender copies from — the last thing picked
	int v = -1;
	for ( const PickedElement & pe : std::as_const( pickedElems ) )
		if ( pe.type == 1 && pe.e0 >= 0 )
			v = pe.e0;
	if ( v < 0 )
		v = *sv.constBegin();
	QModelIndex iVD = model->getIndex( model->getBlockIndex( sb ), "Vertex Data" );
	if ( !iVD.isValid() )
		return;
	normalClipboard = model->get<Vector3>( model->getIndex( iVD, v ), "Normal" );
	normalClipboardValid = true;
	emit gizmoStatus( tr( "Copied normal (%1, %2, %3) from vertex %4" )
		.arg( normalClipboard[0], 0, 'f', 3 ).arg( normalClipboard[1], 0, 'f', 3 )
		.arg( normalClipboard[2], 0, 'f', 3 ).arg( v ) );
}

void GLView::normalsPasteVector()
{
	if ( !normalClipboardValid ) {
		emit gizmoStatus( tr( "Paste Vector: copy a normal first" ) );
		return;
	}
	int sb = -1;
	QSet<int> sv;
	if ( !vertexOpTarget( sb, sv, "Paste Vector" ) )
		return;
	QHash<int, Vector3> acc;
	for ( int v : std::as_const( sv ) )
		acc.insert( v, normalClipboard );
	ChangeValueCommand::createTransaction();
	const int n = tlWriteNormals( model, model->getBlockIndex( sb ), acc, tr( "Normal" ) );
	modelChanged();
	emit gizmoStatus( tr( "Paste Vector: %1 normal(s)" ).arg( n ) );
	update();
}

void GLView::normalsSmoothVectors( float factor, bool armPanel )
{
	int sb = -1;
	QSet<int> sv, faces;
	QVector<Triangle> tris;
	QVector<Vector3> pos;
	if ( !normalsOpContext( sb, sv, faces, tris, pos, "Smooth Vectors" ) )
		return;
	const QVector<PickedElement> seed = pickedElems;
	const int undoBase = model->undoStack ? model->undoStack->index() : 0;
	QModelIndex iShape = model->getBlockIndex( sb );
	QModelIndex iVD = model->getIndex( iShape, "Vertex Data" );

	QVector<Vector3> nrm( pos.size() );
	for ( int v = 0; v < pos.size(); v++ )
		nrm[v] = model->get<Vector3>( model->getIndex( iVD, v ), "Normal" );

	// neighbours across mesh edges, from the whole mesh: smoothing a selection
	// against only its own interior would pull its border away from the rest
	QHash<int, QVector<int>> nbr;
	for ( const Triangle & x : std::as_const( tris ) ) {
		for ( int c = 0; c < 3; c++ ) {
			const int a = x[c], b = x[( c + 1 ) % 3];
			if ( sv.contains( a ) )
				nbr[a].append( b );
			if ( sv.contains( b ) )
				nbr[b].append( a );
		}
	}
	const float f = std::clamp( factor, 0.0f, 1.0f );
	QHash<int, Vector3> acc;
	for ( int v : std::as_const( sv ) ) {
		const QVector<int> & ns = nbr[v];
		if ( ns.isEmpty() || v < 0 || v >= nrm.size() )
			continue;
		Vector3 avg;
		for ( int w : ns )
			avg += nrm.at( w );
		if ( avg.squaredLength() < 1.0e-16f )
			continue;
		avg.normalize();
		acc.insert( v, nrm.at( v ) * ( 1.0f - f ) + avg * f );
	}
	ChangeValueCommand::createTransaction();
	const int n = tlWriteNormals( model, iShape, acc, tr( "Normal" ) );
	modelChanged();
	emit gizmoStatus( tr( "Smooth Vectors: %1 normal(s) at %2" ).arg( n ).arg( f, 0, 'f', 2 ) );

	if ( armPanel && model->undoStack ) {
		lastOpExRerun = [this]( const QVector<TlOpParam> & ps ) {
			normalsSmoothVectors( float( ps.value( 0 ).value ), false );
		};
		QVector<TlOpParam> ps( 1 );
		ps[0].label = tr( "Factor" );
		ps[0].type = TlOpParam::Float;
		ps[0].value = f;
		ps[0].mn = 0.0;
		ps[0].mx = 1.0;
		ps[0].step = 0.05;
		ps[0].decimals = 2;
		armOperatorPanelEx( tr( "Smooth Vectors" ), ps,
			model->undoStack->index() - undoBase, seed );
	}
	update();
}

void GLView::recalcSelectedNormals()
{
	int sb = -1;
	QSet<int> sv;
	if ( !vertexOpTarget( sb, sv, "Recalculate Normals" ) )
		return;
	QModelIndex iShape = model->getBlockIndex( sb );
	ChangeValueCommand::createTransaction();
	tlPushNormalCommands( model, iShape, sv );
	modelChanged();
	emit gizmoStatus( tr( "Recalculated normals of %1 vert(s)" ).arg( sv.size() ) );
}

// ---------------------------------------------------------------------------
// Subdivide / Inset (I)

void GLView::subdivideSelection()
{
	int sb = -1;
	QSet<int> sv;
	if ( !vertexOpTarget( sb, sv, "Subdivide" ) )
		return;
	QModelIndex iShape = model->getBlockIndex( sb );
	QModelIndex iTris = model->getIndex( iShape, "Triangles" );
	const int numTris = model->get<int>( iShape, "Num Triangles" );
	auto ekey = []( int a, int b ) {
		if ( a > b ) std::swap( a, b );
		return ( quint64( quint32( a ) ) << 32 ) | quint32( b );
	};

	// marked edges: explicit edge picks; face picks contribute all 3 edges;
	// otherwise mesh edges with both endpoints selected
	QSet<quint64> marked;
	QSet<int> pickedFaces;
	for ( const PickedElement & pe : std::as_const( pickedElems ) ) {
		if ( pe.type == 2 && pe.e0 != pe.e1 )
			marked << ekey( pe.e0, pe.e1 );
		else if ( pe.type == 3 )
			pickedFaces << pe.e0;
	}
	QVector<Triangle> tris( numTris );
	for ( int t = 0; t < numTris; t++ )
		tris[t] = model->get<Triangle>( model->getIndex( iTris, t ) );
	auto degenerate = []( const Triangle & t ) {
		return t[0] == t[1] || t[1] == t[2] || t[0] == t[2];
	};
	for ( int t : std::as_const( pickedFaces ) ) {
		if ( t < 0 || t >= numTris || degenerate( tris.at( t ) ) )
			continue;
		for ( int e = 0; e < 3; e++ )
			marked << ekey( tris[t][e], tris[t][( e + 1 ) % 3] );
	}
	if ( marked.isEmpty() ) {
		for ( int t = 0; t < numTris; t++ ) {
			if ( degenerate( tris.at( t ) ) )
				continue;
			for ( int e = 0; e < 3; e++ ) {
				const int a = tris[t][e], b = tris[t][( e + 1 ) % 3];
				if ( sv.contains( a ) && sv.contains( b ) )
					marked << ekey( a, b );
			}
		}
	}
	if ( marked.isEmpty() ) {
		emit gizmoStatus( tr( "Subdivide: select edges or faces" ) );
		return;
	}

	// quad-aware (Blender): a marked-diagonal tri pair whose diagonal and all
	// four outer edges are marked subdivides as a QUAD — four sub-quads around
	// a center vertex on the diagonal midpoint; the diagonal itself is not cut
	struct QuadSub { int tA, tB; quint64 diag; int loop[4]; quint64 outer[4]; };
	QVector<QuadSub> quads;
	QSet<int> quadTris;
	{
		const QHash<int, int> & qmap = quadPartnerMap( sb );
		for ( auto qi = qmap.constBegin(); qi != qmap.constEnd(); ++qi ) {
			const int tA = qi.key(), tB = qi.value();
			if ( tA > tB || tA < 0 || tB < 0 || tA >= numTris || tB >= numTris )
				continue;	// each pair once
			const Triangle & ta = tris.at( tA );
			const Triangle & tb = tris.at( tB );
			if ( degenerate( ta ) || degenerate( tb ) )
				continue;
			// diagonal = the shared edge; c / d = the off-diagonal corners
			int a = -1, b = -1, c = -1, d = -1;
			for ( int i = 0; i < 3; i++ ) {
				const bool shared = ( ta[i] == tb[0] || ta[i] == tb[1] || ta[i] == tb[2] );
				if ( !shared )
					c = ta[i];
				else if ( a < 0 )
					a = ta[i];
				else
					b = ta[i];
			}
			for ( int i = 0; i < 3; i++ )
				if ( tb[i] != a && tb[i] != b )
					d = tb[i];
			if ( a < 0 || b < 0 || c < 0 || d < 0 || c == d )
				continue;
			QuadSub q;
			q.tA = tA;
			q.tB = tB;
			q.diag = ekey( a, b );
			if ( !marked.contains( q.diag ) )
				continue;
			// corner loop in tA's winding: c -> x -> d -> y keeps orientation
			const int ci = ( ta[0] == c ) ? 0 : ( ta[1] == c ) ? 1 : 2;
			q.loop[0] = c;
			q.loop[1] = ta[( ci + 1 ) % 3];
			q.loop[2] = d;
			q.loop[3] = ta[( ci + 2 ) % 3];
			bool all = true;
			for ( int i = 0; i < 4; i++ ) {
				q.outer[i] = ekey( q.loop[i], q.loop[( i + 1 ) % 4] );
				all = all && marked.contains( q.outer[i] );
			}
			if ( !all )
				continue;
			quads.append( q );
			quadTris << tA << tB;
		}
		for ( const QuadSub & q : std::as_const( quads ) )
			marked.remove( q.diag );
	}

	const int oldNV = model->get<int>( iShape, "Num Vertices" );
	if ( oldNV + marked.size() + quads.size() > 0xFFFF ) {
		emit gizmoStatus( tr( "Subdivide: would exceed the 65,535-vertex limit" ) );
		return;
	}

	const QPersistentModelIndex pShape( iShape );
	const QVector<quint64> markedList( marked.constBegin(), marked.constEnd() );
	auto applySubdivide = [this, pShape, markedList, ekey, quads, quadTris]() {
		QModelIndex iS( pShape );
		if ( !iS.isValid() )
			return;
		QModelIndex iVD = model->getIndex( iS, "Vertex Data" );
		QModelIndex iT = model->getIndex( iS, "Triangles" );
		const int nv = model->get<int>( iS, "Num Vertices" );
		const int nt = model->get<int>( iS, "Num Triangles" );
		const int ds = model->get<int>( iS, "Data Size" );
		const int stride = ( nv > 0 ) ? ( ds - nt * 6 ) / nv : 0;
		QVector<Triangle> tv( nt );
		for ( int t = 0; t < nt; t++ )
			tv[t] = model->get<Triangle>( model->getIndex( iT, t ) );

		model->setState( BaseModel::Processing );
		// midpoint vert per marked edge, plus a center vert per quad
		model->set<int>( iS, "Num Vertices", nv + markedList.size() + quads.size() );
		model->updateArraySize( iVD );
		QHash<quint64, int> mid;
		int nvi = nv;
		for ( quint64 k : markedList ) {
			const int a = int( k >> 32 ), b = int( k & 0xFFFFFFFFu );
			tlWriteLerpVertex( model, iS, nvi, a, b, 0.5f );
			mid.insert( k, nvi++ );
		}
		const int centerBase = nvi;
		for ( const QuadSub & q : quads ) {
			tlWriteLerpVertex( model, iS, nvi,
				int( q.diag >> 32 ), int( q.diag & 0xFFFFFFFFu ), 0.5f );
			nvi++;
		}
		// re-split each affected triangle by its marked-edge count
		QVector<Triangle> out;
		out.reserve( nt * 2 );
		QSet<int> touched;
		for ( int t = 0; t < nt; t++ ) {
			if ( quadTris.contains( t ) )
				continue;	// re-emitted below as a quad grid
			const Triangle & tr = tv.at( t );
			if ( tr[0] == tr[1] || tr[1] == tr[2] || tr[0] == tr[2] ) {
				out.append( tr );
				continue;
			}
			int m[3];
			int count = 0;
			for ( int e = 0; e < 3; e++ ) {
				m[e] = mid.value( ekey( tr[e], tr[( e + 1 ) % 3] ), -1 );
				if ( m[e] >= 0 )
					count++;
			}
			if ( count == 0 ) {
				out.append( tr );
				continue;
			}
			touched << tr[0] << tr[1] << tr[2];
			for ( int e = 0; e < 3; e++ )
				if ( m[e] >= 0 )
					touched << m[e];
			const quint16 a = tr[0], b = tr[1], c = tr[2];
			const int mab = m[0], mbc = m[1], mca = m[2];
			if ( count == 3 ) {
				out.append( Triangle( a, quint16( mab ), quint16( mca ) ) );
				out.append( Triangle( quint16( mab ), b, quint16( mbc ) ) );
				out.append( Triangle( quint16( mca ), quint16( mbc ), c ) );
				out.append( Triangle( quint16( mab ), quint16( mbc ), quint16( mca ) ) );
			} else if ( count == 2 ) {
				// rotate so the two marked edges are (a,b) and (b,c)
				quint16 p = a, q = b, r = c;
				int m1 = mab, m2 = mbc;
				if ( mab >= 0 && mca >= 0 ) {
					p = c; q = a; r = b;
					m1 = mca; m2 = mab;
				} else if ( mbc >= 0 && mca >= 0 ) {
					p = b; q = c; r = a;
					m1 = mbc; m2 = mca;
				}
				out.append( Triangle( quint16( m1 ), q, quint16( m2 ) ) );
				out.append( Triangle( p, quint16( m1 ), quint16( m2 ) ) );
				out.append( Triangle( p, quint16( m2 ), r ) );
			} else {
				// rotate so the marked edge is (a,b)
				quint16 p = a, q = b, r = c;
				int m1 = mab;
				if ( mbc >= 0 ) {
					p = b; q = c; r = a;
					m1 = mbc;
				} else if ( mca >= 0 ) {
					p = c; q = a; r = b;
					m1 = mca;
				}
				out.append( Triangle( p, quint16( m1 ), r ) );
				out.append( Triangle( quint16( m1 ), q, r ) );
			}
		}
		// quad grids: 4 sub-quads (8 tris) around the center vertex, wound
		// like the original pair
		for ( int qi = 0; qi < quads.size(); qi++ ) {
			const QuadSub & q = quads.at( qi );
			const int X = centerBase + qi;
			int M[4];
			bool okAll = true;
			for ( int i = 0; i < 4; i++ ) {
				M[i] = mid.value( q.outer[i], -1 );
				okAll = okAll && M[i] >= 0;
			}
			if ( !okAll ) {	// cannot happen by construction; keep the originals
				out.append( tv.at( q.tA ) );
				out.append( tv.at( q.tB ) );
				continue;
			}
			for ( int i = 0; i < 4; i++ ) {
				const quint16 p0 = quint16( q.loop[i] ), p1 = quint16( M[i] );
				const quint16 p2 = quint16( X ), p3 = quint16( M[( i + 3 ) % 4] );
				out.append( Triangle( p0, p1, p3 ) );
				out.append( Triangle( p1, p2, p3 ) );
			}
			for ( int i = 0; i < 4; i++ )
				touched << q.loop[i] << M[i];
			touched << X;
		}
		model->set<int>( iS, "Num Triangles", out.size() );
		model->updateArraySize( iT );
		for ( int t = 0; t < out.size(); t++ )
			model->set<Triangle>( model->getIndex( iT, t ), out.at( t ) );
		if ( stride > 0 )
			model->set<int>( iS, "Data Size",
				( nv + int( markedList.size() ) + int( quads.size() ) ) * stride + out.size() * 6 );
		tlRecalcNormalsSubset( model, iS, touched );
		tlUpdateBounds( model, iS );
		model->restoreState();
		model->dataChanged( QModelIndex( iS ), QModelIndex( iS ) );
	};

	// re-record the quad marks against the new vertex count: surviving old diagonals keep their indices
	// (vertices are only appended), a cut diagonal's mark dies with its edge, and each subdivided quad trades
	// its diagonal for the four sub-quad diagonals.
	QSet<quint64> newMarks = quadMarksFor( sb );
	const bool marksUpdate = !newMarks.isEmpty() || !quads.isEmpty();
	if ( marksUpdate ) {
		for ( auto it = newMarks.begin(); it != newMarks.end(); ) {
			if ( marked.contains( *it ) )
				it = newMarks.erase( it );
			else
				++it;
		}
		QHash<quint64, int> midIdx;
		for ( int i = 0; i < markedList.size(); i++ )
			midIdx.insert( markedList.at( i ), oldNV + i );
		for ( const QuadSub & q : std::as_const( quads ) ) {
			newMarks.remove( q.diag );
			int M[4];
			bool okAll = true;
			for ( int i = 0; i < 4; i++ ) {
				M[i] = midIdx.value( q.outer[i], -1 );
				okAll = okAll && M[i] >= 0;
			}
			if ( !okAll )
				continue;
			for ( int i = 0; i < 4; i++ )
				newMarks.insert( ekey( M[i], M[( i + 3 ) % 4] ) );
		}
	}

	if ( model->undoStack ) {
		if ( marksUpdate )
			model->undoStack->beginMacro( tr( "Subdivide" ) );
		model->undoStack->push( new TlShapeStateCommand( model, iShape, tr( "Subdivide" ), applySubdivide ) );
		if ( marksUpdate ) {
			setQuadMarks( sb, newMarks, tr( "Subdivide" ),
				oldNV + markedList.size() + quads.size() );
			model->undoStack->endMacro();
		}
	} else {
		applySubdivide();
	}
	modelChanged();
	emit gizmoStatus( quads.isEmpty()
		? tr( "Subdivided %1 edge(s)" ).arg( marked.size() )
		: tr( "Subdivided %1 edge(s) and %2 quad(s)" ).arg( marked.size() ).arg( quads.size() ) );
}

//! Inset the region described by an extrude plan: create it like a zero-offset
//! extrude, then pull the duplicated boundary inward (and the whole cap along
//! the region normal by depth).
static void tlInsetApply( NifModel * model, const QModelIndex & iShape,
	const TlExtrudePlan & plan, float thickness, float depth )
{
	tlExtrudeApplyPlan( model, iShape, plan, Vector3(), false );
	QModelIndex iVD = model->getIndex( iShape, "Vertex Data" );
	if ( !iVD.isValid() )
		return;
	auto readPos = [&]( int v ) {
		return model->get<Vector3>( model->getIndex( iVD, v ), "Vertex" );
	};
	// region centroid + average normal from the (re-pointed) cap faces
	QModelIndex iTris = model->getIndex( iShape, "Triangles" );
	Vector3 nrm;
	for ( int f : plan.repointFaces ) {
		Triangle tr = model->get<Triangle>( model->getIndex( iTris, f ) );
		nrm += Vector3::crossproduct( readPos( tr[1] ) - readPos( tr[0] ),
			readPos( tr[2] ) - readPos( tr[0] ) );
	}
	if ( nrm.squaredLength() > 1.0e-12f )
		nrm.normalize();
	Vector3 centroid;
	int cn = 0;
	for ( int v : plan.capVerts ) {
		centroid += readPos( v );
		cn++;
	}
	if ( cn > 0 )
		centroid /= float( cn );

	model->setState( BaseModel::Processing );
	QSet<int> dupSet;
	for ( auto it = plan.vremap.constBegin(); it != plan.vremap.constEnd(); ++it )
		dupSet << it.value();
	for ( int v : plan.capVerts ) {
		Vector3 p = readPos( v );
		Vector3 target = p + nrm * depth;
		if ( dupSet.contains( v ) ) {
			// duplicated boundary vert: pull inward, perpendicular to the normal
			Vector3 in = centroid - p;
			in -= nrm * Vector3::dotproduct( in, nrm );
			const float len = in.length();
			if ( len > 1.0e-6f )
				target += in * std::min( thickness / len, 1.0f );
		}
		tlSetVertexLocal( model, iShape, v, target );
	}
	QSet<int> touched = plan.capVerts;
	for ( int v : std::as_const( plan.dupVerts ) )
		touched << v;
	tlRecalcNormalsSubset( model, iShape, touched );
	tlUpdateBounds( model, iShape );
	model->restoreState();
	model->dataChanged( QModelIndex( iShape ), QModelIndex( iShape ) );
}

void GLView::insetRegion()
{
	int sb = -1;
	QSet<int> sv;
	if ( !vertexOpTarget( sb, sv, "Inset" ) )
		return;
	QModelIndex iShape = model->getBlockIndex( sb );
	QSet<int> sfx;
	for ( const PickedElement & pe : std::as_const( pickedElems ) )
		if ( pe.type == 3 )
			sfx << pe.e0;
	TlExtrudePlan plan;
	QString err;
	if ( !tlExtrudePlanBuild( model, iShape, sv, sfx, {}, plan, err ) ) {
		emit gizmoStatus( err );
		return;
	}
	if ( plan.repointFaces.isEmpty() ) {
		emit gizmoStatus( tr( "Inset needs a face region (select whole faces)" ) );
		return;
	}
	const QVector<PickedElement> seed = pickedElems;
	const QPersistentModelIndex pShape( iShape );
	if ( !model->undoStack )
		return;
	const int base = model->undoStack->index();
	model->undoStack->push( new TlExtrudeCommand( model, iShape, plan, tr( "Inset" ),
		[this, pShape, plan]() { tlInsetApply( model, QModelIndex( pShape ), plan, 0.0f, 0.0f ); } ) );
	modelChanged();
	lastOpExRerun = [this, sb, sv, sfx, pShape]( const QVector<TlOpParam> & ps ) {
		QModelIndex iS( pShape );
		TlExtrudePlan p2;
		QString e2;
		if ( !iS.isValid() || !tlExtrudePlanBuild( model, iS, sv, sfx, {}, p2, e2 )
			|| p2.repointFaces.isEmpty() )
			return;
		const float thickness = float( ps.value( 0 ).value );
		const float depth = float( ps.value( 1 ).value );
		model->undoStack->push( new TlExtrudeCommand( model, iS, p2, tr( "Inset" ),
			[this, pShape, p2, thickness, depth]() {
				tlInsetApply( model, QModelIndex( pShape ), p2, thickness, depth );
			} ) );
		modelChanged();
	};
	QVector<TlOpParam> ps( 2 );
	ps[0].label = tr( "Thickness" );
	ps[0].type = TlOpParam::Float;
	ps[0].value = 0.0;
	ps[0].mn = 0.0;
	ps[0].step = 0.01;
	ps[0].decimals = 4;
	ps[1].label = tr( "Depth" );
	ps[1].type = TlOpParam::Float;
	ps[1].value = 0.0;
	ps[1].step = 0.01;
	ps[1].decimals = 4;
	armOperatorPanelEx( tr( "Inset Faces" ), ps, model->undoStack->index() - base, seed );
	emit gizmoStatus( tr( "Inset armed: scrub Thickness / Depth in the panel (%1 face(s))" )
		.arg( plan.repointFaces.size() ) );
}

// ---------------------------------------------------------------------------
// Quad layer: Blender-style quads over the triangle-only NIF. A quad is a
// tri pair whose shared edge is marked as a diagonal; the NIF data stays
// triangles at all times, so saving needs no triangulation step.

//! Undo/redo for a shape's diagonal-mark set (view-layer state, but users
//! expect Ctrl+Z for Make Face / Tris to Quads / Triangulate)
class TlQuadMarksCommand final : public QUndoCommand
{
public:
	TlQuadMarksCommand( GLView * view, int shapeBlock,
		const QSet<quint64> & newMarks, int newVertCount, const QString & text )
		: gv( view ), sb( shapeBlock ), after( newMarks ), nvAfter( newVertCount )
	{
		before = gv->quadDiagonals.value( sb );
		nvBefore = gv->quadMarkVerts.value( sb, -1 );
		setText( text );
	}
	void undo() override
	{
		gv->quadDiagonals[sb] = before;
		gv->quadMarkVerts[sb] = nvBefore;
		gv->quadPartnerCache.remove( sb );
		gv->invalidateOverlayCaches();
		gv->update();
	}
	void redo() override
	{
		gv->quadDiagonals[sb] = after;
		gv->quadMarkVerts[sb] = nvAfter;
		gv->quadPartnerCache.remove( sb );
		gv->invalidateOverlayCaches();
		gv->update();
	}
private:
	GLView *	gv;
	int	sb;
	QSet<quint64>	before, after;
	int	nvBefore = -1, nvAfter = -1;
};

const QSet<quint64> GLView::quadMarksFor( int shapeBlock ) const
{
	// a changed vertex count means the indices the marks were recorded
	// against no longer line up: treat the whole set as stale
	auto it = quadDiagonals.constFind( shapeBlock );
	if ( it == quadDiagonals.constEnd() || it->isEmpty() )
		return QSet<quint64>();
	Shape * s = shapeForBlock( shapeBlock );
	if ( !s || quadMarkVerts.value( shapeBlock, -1 ) != s->verts.size() )
		return QSet<quint64>();
	return *it;
}

bool GLView::isQuadDiagonal( int shapeBlock, int a, int b ) const
{
	auto it = quadDiagonals.constFind( shapeBlock );
	if ( it == quadDiagonals.constEnd() )
		return false;
	Shape * s = shapeForBlock( shapeBlock );
	if ( !s || quadMarkVerts.value( shapeBlock, -1 ) != s->verts.size() )
		return false;
	return it->contains( quadEdgeKey( a, b ) );
}

int GLView::quadPartnerTri( int shapeBlock, int tri ) const
{
	const QSet<quint64> marks = quadMarksFor( shapeBlock );
	if ( marks.isEmpty() )
		return -1;
	Shape * s = shapeForBlock( shapeBlock );
	if ( !s || tri < 0 || tri >= s->triangles.size() )
		return -1;
	const Triangle & t = s->triangles.at( tri );
	if ( t[0] == t[1] || t[1] == t[2] || t[0] == t[2] )
		return -1;
	for ( int e = 0; e < 3; e++ ) {
		const int a = t[e], b = t[( e + 1 ) % 3];
		if ( !marks.contains( quadEdgeKey( a, b ) ) )
			continue;
		// the partner is the one other non-degenerate triangle on this edge
		int partner = -1;
		for ( int ti = 0; ti < s->triangles.size(); ti++ ) {
			if ( ti == tri )
				continue;
			const Triangle & o = s->triangles.at( ti );
			if ( o[0] == o[1] || o[1] == o[2] || o[0] == o[2] )
				continue;
			int hits = 0;
			for ( int c = 0; c < 3; c++ )
				hits += int( o[c] == a || o[c] == b );
			if ( hits == 2 ) {
				if ( partner >= 0 ) {	// non-manifold edge: no unique partner
					partner = -1;
					break;
				}
				partner = ti;
			}
		}
		if ( partner >= 0 )
			return partner;
	}
	return -1;
}

void GLView::setQuadMarks( int shapeBlock, const QSet<quint64> & marks, const QString & opName,
	int vertCountOverride )
{
	Shape * s = shapeForBlock( shapeBlock );
	if ( !s || !model || !model->undoStack )
		return;
	model->undoStack->push( new TlQuadMarksCommand( this, shapeBlock, marks,
		vertCountOverride >= 0 ? vertCountOverride : s->verts.size(), opName ) );
}

void GLView::makeFace()
{
	// Blender F: two adjacent face-picked triangles (or the four corners of
	// a tri pair) form a quad by marking their shared edge; anything else
	// falls through to the fill / bridge operator
	do {
		if ( !model || !editMode || pickedElems.isEmpty() )
			break;
		int sb = -1;
		QVector<int> faces;
		QSet<int> verts;
		bool other = false;
		for ( const PickedElement & pe : std::as_const( pickedElems ) ) {
			if ( sb >= 0 && pe.shapeBlock != sb ) { other = true; break; }
			sb = pe.shapeBlock;
			if ( pe.type == 3 )
				faces << pe.e0;
			else if ( pe.type == 1 )
				verts << pe.e0;
			else
				other = true;
		}
		Shape * s = ( !other && sb >= 0 ) ? shapeForBlock( sb ) : nullptr;
		if ( !s )
			break;
		auto degenerate = []( const Triangle & t ) {
			return t[0] == t[1] || t[1] == t[2] || t[0] == t[2];
		};
		int tA = -1, tB = -1;
		if ( faces.size() == 2 && verts.isEmpty() ) {
			tA = faces.at( 0 );
			tB = faces.at( 1 );
		} else if ( faces.isEmpty() && verts.size() == 4 ) {
			// exactly the two triangles covered by the four picked corners
			for ( int ti = 0; ti < s->triangles.size(); ti++ ) {
				const Triangle & t = s->triangles.at( ti );
				if ( degenerate( t ) )
					continue;
				if ( verts.contains( t[0] ) && verts.contains( t[1] ) && verts.contains( t[2] ) ) {
					if ( tA < 0 )
						tA = ti;
					else if ( tB < 0 )
						tB = ti;
					else { tA = tB = -1; break; }	// more than two: ambiguous
				}
			}
		}
		if ( tA < 0 || tB < 0 || tA == tB
			|| tA >= s->triangles.size() || tB >= s->triangles.size() )
			break;
		const Triangle & ta = s->triangles.at( tA );
		const Triangle & tb = s->triangles.at( tB );
		if ( degenerate( ta ) || degenerate( tb ) )
			break;
		// the shared edge
		int shared[2] = { -1, -1 };
		int n = 0;
		for ( int i = 0; i < 3 && n < 2; i++ )
			for ( int j = 0; j < 3; j++ )
				if ( ta[i] == tb[j] ) { shared[n++] = ta[i]; break; }
		if ( n != 2 )
			break;
		QSet<quint64> marks = quadMarksFor( sb );
		const quint64 k = quadEdgeKey( shared[0], shared[1] );
		if ( marks.contains( k ) )
			break;	// already a quad: fall through (F is also fill)
		// a triangle can only be half of ONE quad: a second diagonal on the
		// same tri would hide two of its edges and make the partner lookup
		// edge-order dependent
		auto inQuad = [&]( const Triangle & t ) {
			for ( int e = 0; e < 3; e++ )
				if ( marks.contains( quadEdgeKey( t[e], t[( e + 1 ) % 3] ) ) )
					return true;
			return false;
		};
		if ( inQuad( ta ) || inQuad( tb ) ) {
			emit gizmoStatus( tr( "Make Face: a triangle already belongs to a quad (Triangulate it first)" ) );
			update();
			return;
		}
		marks.insert( k );
		setQuadMarks( sb, marks, tr( "Make Quad" ) );
		emit gizmoStatus( tr( "Quad formed (triangulated automatically on save)" ) );
		update();
		return;
	} while ( false );

	smartConnect();
}

//! Edge -> the (up to two) non-degenerate triangles on it; n saturates at 3 so a non-manifold edge is
//! detectable without storing every triangle.
struct TlEdgeTris { int t0 = -1, t1 = -1; int n = 0; };

static QHash<quint64, TlEdgeTris> tlBuildEdgeTris( Shape * s )
{
	QHash<quint64, TlEdgeTris> adj;
	adj.reserve( s->triangles.size() * 3 / 2 );
	for ( int ti = 0; ti < s->triangles.size(); ti++ ) {
		const Triangle & t = s->triangles.at( ti );
		if ( t[0] == t[1] || t[1] == t[2] || t[0] == t[2] )
			continue;
		for ( int e = 0; e < 3; e++ ) {
			TlEdgeTris & et = adj[GLView::quadEdgeKey( t[e], t[( e + 1 ) % 3] )];
			if ( et.n == 0 )
				et.t0 = ti;
			else if ( et.n == 1 )
				et.t1 = ti;
			if ( et.n < 3 )
				et.n++;
		}
	}
	return adj;
}

//! quadPartnerTri() via the prebuilt adjacency: the one other triangle on a
//! marked edge of tri, or -1 (non-manifold edges have no unique partner)
static int tlQuadPartnerVia( const QSet<quint64> & marks,
	const QHash<quint64, TlEdgeTris> & adj, Shape * s, int tri )
{
	if ( marks.isEmpty() || !s || tri < 0 || tri >= s->triangles.size() )
		return -1;
	const Triangle & t = s->triangles.at( tri );
	if ( t[0] == t[1] || t[1] == t[2] || t[0] == t[2] )
		return -1;
	for ( int e = 0; e < 3; e++ ) {
		const quint64 k = GLView::quadEdgeKey( t[e], t[( e + 1 ) % 3] );
		if ( !marks.contains( k ) )
			continue;
		const TlEdgeTris et = adj.value( k );
		if ( et.n != 2 )
			continue;
		const int other = ( et.t0 == tri ) ? et.t1 : et.t0;
		if ( other >= 0 && other != tri )
			return other;
	}
	return -1;
}

const QHash<int, int> & GLView::quadPartnerMap( int shapeBlock ) const
{
	static const QHash<int, int> empty;
	Shape * s = shapeForBlock( shapeBlock );
	const QSet<quint64> marks = quadMarksFor( shapeBlock );
	if ( !s || marks.isEmpty() )
		return empty;
	auto it = quadPartnerCache.constFind( shapeBlock );
	if ( it != quadPartnerCache.constEnd() && it->first == s->verts.size() )
		return it->second;
	QHash<int, int> map;
	const QHash<quint64, TlEdgeTris> adj = tlBuildEdgeTris( s );
	for ( auto et = adj.constBegin(); et != adj.constEnd(); ++et ) {
		if ( et.value().n != 2 || !marks.contains( et.key() ) )
			continue;
		map.insert( et.value().t0, et.value().t1 );
		map.insert( et.value().t1, et.value().t0 );
	}
	QPair<int, QHash<int, int>> & slot = quadPartnerCache[shapeBlock];
	slot.first = s->verts.size();
	slot.second = map;
	return slot.second;
}

bool GLView::buildFacePick( int shapeBlock, int tri, PickedElement & pe ) const
{
	Shape * s = shapeForBlock( shapeBlock );
	if ( !s || tri < 0 || tri >= s->triangles.size() )
		return false;
	const Triangle & t = s->triangles.at( tri );
	if ( t[0] >= s->verts.size() || t[1] >= s->verts.size() || t[2] >= s->verts.size() )
		return false;
	Transform wt = shapeRenderTrans( s );
	pe = PickedElement();
	pe.shapeBlock = shapeBlock;
	pe.type = 3;
	pe.e0 = tri;
	pe.wA = wt * editVertexLocal( s, t[0] );
	pe.wB = wt * editVertexLocal( s, t[1] );
	pe.wC = wt * editVertexLocal( s, t[2] );
	pe.worldPos = ( pe.wA + pe.wB + pe.wC ) / 3.0f;
	Vector3 n = Vector3::crossproduct( pe.wB - pe.wA, pe.wC - pe.wA );
	n.normalize();
	pe.worldNormal = n;
	return true;
}

void GLView::expandQuadPartners( QVector<PickedElement> & elems ) const
{
	auto key = []( int sb, int t ) {
		return ( quint64( quint32( sb ) ) << 32 ) | quint32( t );
	};
	QSet<quint64> have;
	for ( const PickedElement & pe : std::as_const( elems ) )
		if ( pe.type == 3 )
			have.insert( key( pe.shapeBlock, pe.e0 ) );
	if ( have.isEmpty() )
		return;
	const int n = elems.size();
	for ( int i = 0; i < n; i++ ) {
		const PickedElement & pe = elems.at( i );
		if ( pe.type != 3 )
			continue;
		const int tj = quadPartnerMap( pe.shapeBlock ).value( pe.e0, -1 );
		if ( tj < 0 || have.contains( key( pe.shapeBlock, tj ) ) )
			continue;
		PickedElement partner;
		if ( buildFacePick( pe.shapeBlock, tj, partner ) ) {
			have.insert( key( pe.shapeBlock, tj ) );
			elems.append( partner );
		}
	}
}

void GLView::trisToQuads( float maxFaceAngleDeg, float maxShapeAngleDeg, bool armPanel )
{
	if ( !model || !editMode ) {
		emit gizmoStatus( tr( "Tris to Quads needs edit mode" ) );
		return;
	}
	const QVector<PickedElement> seed = pickedElems;
	const int undoBase = model->undoStack ? model->undoStack->index() : 0;
	// group the face selection per shape
	QHash<int, QSet<int>> selFaces;
	for ( const PickedElement & pe : std::as_const( pickedElems ) )
		if ( pe.type == 3 )
			selFaces[pe.shapeBlock].insert( pe.e0 );
	if ( selFaces.isEmpty() ) {
		// vertex / edge pick modes (Blender's implicit rule): a face counts
		// as selected when all three of its vertices are covered by the
		// selection, so Alt+J works from any select mode
		const QHash<int, QSet<int>> byVerts = pickedVertexRefs();
		for ( auto it = byVerts.constBegin(); it != byVerts.constEnd(); ++it ) {
			Shape * vs = shapeForBlock( it.key() );
			if ( !vs )
				continue;
			const QSet<int> & sv = it.value();
			for ( int t = 0; t < vs->triangles.size(); t++ ) {
				const Triangle & tri = vs->triangles.at( t );
				if ( sv.contains( tri[0] ) && sv.contains( tri[1] ) && sv.contains( tri[2] ) )
					selFaces[it.key()].insert( t );
			}
		}
	}
	if ( selFaces.isEmpty() ) {
		emit gizmoStatus( tr( "Tris to Quads: select the faces (or their verts/edges) to join — A selects all" ) );
		return;
	}
	const float cosFace = std::cos( deg2rad( maxFaceAngleDeg ) );
	int joined = 0;
	for ( auto it = selFaces.constBegin(); it != selFaces.constEnd(); ++it ) {
		const int sb = it.key();
		Shape * s = shapeForBlock( sb );
		if ( !s )
			continue;
		const QSet<int> & sel = it.value();
		auto degenerate = []( const Triangle & t ) {
			return t[0] == t[1] || t[1] == t[2] || t[0] == t[2];
		};
		auto triNormal = [&]( int ti ) {
			const Triangle & t = s->triangles.at( ti );
			Vector3 n = Vector3::crossproduct(
				editVertexLocal( s, t[1] ) - editVertexLocal( s, t[0] ),
				editVertexLocal( s, t[2] ) - editVertexLocal( s, t[0] ) );
			n.normalize();
			return n;
		};
		auto thirdVert = [&]( int ti, int a, int b ) {
			const Triangle & t = s->triangles.at( ti );
			for ( int c = 0; c < 3; c++ )
				if ( t[c] != a && t[c] != b )
					return int( t[c] );
			return -1;
		};
		QSet<quint64> marks = quadMarksFor( sb );
		// triangles already in quads are not up for pairing (O(1) partner
		// lookups via the prebuilt adjacency; only needed when marks exist)
		QSet<int> taken;
		if ( !marks.isEmpty() ) {
			const QHash<quint64, TlEdgeTris> adj = tlBuildEdgeTris( s );
			for ( int ti : sel )
				if ( tlQuadPartnerVia( marks, adj, s, ti ) >= 0 )
					taken << ti;
		}
		// candidate shared edges between two free selected triangles
		QHash<quint64, QVector<int>> edgeTris;
		for ( int ti : sel ) {
			if ( taken.contains( ti ) || ti < 0 || ti >= s->triangles.size() )
				continue;
			const Triangle & t = s->triangles.at( ti );
			if ( degenerate( t ) )
				continue;
			for ( int e = 0; e < 3; e++ )
				edgeTris[quadEdgeKey( t[e], t[( e + 1 ) % 3] )] << ti;
		}
		struct Cand { quint64 key; int tA, tB; float cost; };
		QVector<Cand> cands;
		for ( auto et = edgeTris.constBegin(); et != edgeTris.constEnd(); ++et ) {
			if ( et.value().size() != 2 )
				continue;
			const int tA = et.value().at( 0 ), tB = et.value().at( 1 );
			// face angle: reject folds
			const Vector3 nA = triNormal( tA ), nB = triNormal( tB );
			const float d = Vector3::dotproduct( nA, nB );
			if ( d < cosFace )
				continue;
			// quad shape: corner angles' worst deviation from 90 degrees
			const int a = int( et.key() >> 32 ), b = int( et.key() & 0xFFFFFFFF );
			const int c = thirdVert( tA, a, b ), e = thirdVert( tB, a, b );
			if ( c < 0 || e < 0 || c == e )
				continue;
			const Vector3 P[4] = { editVertexLocal( s, c ), editVertexLocal( s, a ),
				editVertexLocal( s, e ), editVertexLocal( s, b ) };
			float worst = 0.0f;
			for ( int i = 0; i < 4; i++ ) {
				Vector3 u = P[( i + 3 ) % 4] - P[i];
				Vector3 v = P[( i + 1 ) % 4] - P[i];
				const float len = u.length() * v.length();
				if ( len < 1.0e-12f ) { worst = 1.0e9f; break; }
				const float ang = rad2deg(
					std::acos( std::clamp( Vector3::dotproduct( u, v ) / len, -1.0f, 1.0f ) ) );
				worst = std::max( worst, std::fabs( ang - 90.0f ) );
			}
			if ( worst > maxShapeAngleDeg )
				continue;
			Cand cd;
			cd.key = et.key();
			cd.tA = tA;
			cd.tB = tB;
			cd.cost = worst + rad2deg( std::acos( std::clamp( d, -1.0f, 1.0f ) ) );
			cands.append( cd );
		}
		std::sort( cands.begin(), cands.end(),
			[]( const Cand & x, const Cand & y ) { return x.cost < y.cost; } );
		QSet<int> used;
		int shapeJoined = 0;
		for ( const Cand & cd : std::as_const( cands ) ) {
			if ( used.contains( cd.tA ) || used.contains( cd.tB ) )
				continue;
			used << cd.tA << cd.tB;
			marks.insert( cd.key );
			shapeJoined++;
		}
		if ( shapeJoined > 0 ) {
			setQuadMarks( sb, marks, tr( "Tris to Quads" ) );
			joined += shapeJoined;
		}
	}
	emit gizmoStatus( joined > 0
		? tr( "Tris to Quads: %1 quad(s) formed" ).arg( joined )
		: tr( "Tris to Quads: no pair within the angle limits" ) );
	if ( joined > 0 && armPanel && model->undoStack ) {
		// Blender-style adjust-last-operation panel: scrub the angle limits
		lastOpExRerun = [this]( const QVector<TlOpParam> & ps ) {
			trisToQuads( float( ps.value( 0 ).value ), float( ps.value( 1 ).value ), false );
		};
		QVector<TlOpParam> ps( 2 );
		ps[0].label = tr( "Max Face Angle°" );
		ps[0].type = TlOpParam::Float;
		ps[0].value = maxFaceAngleDeg;
		ps[0].mn = 0.0;
		ps[0].mx = 180.0;
		ps[0].step = 1.0;
		ps[0].decimals = 1;
		ps[1].label = tr( "Max Shape Angle°" );
		ps[1].type = TlOpParam::Float;
		ps[1].value = maxShapeAngleDeg;
		ps[1].mn = 0.0;
		ps[1].mx = 180.0;
		ps[1].step = 1.0;
		ps[1].decimals = 1;
		armOperatorPanelEx( tr( "Tris to Quads" ), ps,
			model->undoStack->index() - undoBase, seed );
	}
	update();
}

void GLView::triangulateSelection( int diagonalMode, bool armPanel )
{
	if ( !model || !editMode ) {
		emit gizmoStatus( tr( "Triangulate needs edit mode" ) );
		return;
	}
	const QVector<PickedElement> seed = pickedElems;
	const int undoBase = model->undoStack ? model->undoStack->index() : 0;
	QHash<int, QSet<int>> selFaces;
	for ( const PickedElement & pe : std::as_const( pickedElems ) )
		if ( pe.type == 3 )
			selFaces[pe.shapeBlock].insert( pe.e0 );
	if ( selFaces.isEmpty() ) {
		emit gizmoStatus( tr( "Triangulate: select the quads to split" ) );
		return;
	}
	int split = 0;
	for ( auto it = selFaces.constBegin(); it != selFaces.constEnd(); ++it ) {
		const int sb = it.key();
		Shape * s = shapeForBlock( sb );
		if ( !s )
			continue;
		QSet<quint64> marks = quadMarksFor( sb );
		if ( marks.isEmpty() )
			continue;
		QModelIndex iShape = model->getBlockIndex( sb );
		QModelIndex iTris = model->getIndex( iShape, "Triangles" );
		if ( !iTris.isValid() )
			continue;
		// collect the quads whose both halves are in the selection (O(1)
		// partner lookups via the prebuilt adjacency)
		const QHash<quint64, TlEdgeTris> adj = tlBuildEdgeTris( s );
		struct Quad { quint64 key; int tA, tB; };
		QVector<Quad> quads;
		QSet<int> seen;
		for ( int ti : it.value() ) {
			if ( seen.contains( ti ) )
				continue;
			const int tj = tlQuadPartnerVia( marks, adj, s, ti );
			if ( tj < 0 || !it.value().contains( tj ) )
				continue;
			seen << ti << tj;
			// the marked shared edge
			const Triangle & t = s->triangles.at( ti );
			for ( int e = 0; e < 3; e++ ) {
				const quint64 k = quadEdgeKey( t[e], t[( e + 1 ) % 3] );
				if ( marks.contains( k ) ) {
					Quad q;
					q.key = k;
					q.tA = ti;
					q.tB = tj;
					quads.append( q );
					break;
				}
			}
		}
		if ( quads.isEmpty() )
			continue;
		// diagonal flips (everything except "keep") rewrite the two triangles
		QVector<QPair<int, Triangle>> rewrites;
		for ( const Quad & q : std::as_const( quads ) ) {
			marks.remove( q.key );
			if ( diagonalMode == 0 )
				continue;
			const int a = int( q.key >> 32 ), b = int( q.key & 0xFFFFFFFF );
			auto thirdVert = [&]( int ti ) {
				const Triangle & t = s->triangles.at( ti );
				for ( int c = 0; c < 3; c++ )
					if ( t[c] != a && t[c] != b )
						return int( t[c] );
				return -1;
			};
			const int c = thirdVert( q.tA ), d = thirdVert( q.tB );
			if ( c < 0 || d < 0 || c == d )
				continue;
			const Vector3 pa = editVertexLocal( s, a ), pb = editVertexLocal( s, b );
			const Vector3 pc = editVertexLocal( s, c ), pd = editVertexLocal( s, d );
			bool flip = false;
			if ( diagonalMode == 2 )
				flip = ( pc - pd ).length() < ( pa - pb ).length();
			else if ( diagonalMode == 3 )
				flip = ( pc - pd ).length() > ( pa - pb ).length();
			else {
				// beauty: Delaunay max-min-angle criterion on the quad c,a,d,b
				auto minAngle = []( const Vector3 & x, const Vector3 & y, const Vector3 & z ) {
					auto ang = []( const Vector3 & u, const Vector3 & v ) {
						const float len = u.length() * v.length();
						return ( len < 1.0e-12f ) ? 0.0f
							: std::acos( std::clamp( Vector3::dotproduct( u, v ) / len, -1.0f, 1.0f ) );
					};
					return std::min( { ang( y - x, z - x ), ang( x - y, z - y ), ang( x - z, y - z ) } );
				};
				const float keepMin = std::min( minAngle( pa, pb, pc ), minAngle( pa, pb, pd ) );
				const float flipMin = std::min( minAngle( pc, pd, pa ), minAngle( pc, pd, pb ) );
				flip = flipMin > keepMin + 1.0e-6f;
			}
			if ( !flip )
				continue;
			// quad perimeter loop c -> a -> d -> b, wound like the original pair
			Vector3 loopN = Vector3::crossproduct( pa - pc, pd - pc )
				+ Vector3::crossproduct( pd - pc, pb - pc );
			const Triangle & tOld = s->triangles.at( q.tA );
			Vector3 oldN = Vector3::crossproduct(
				editVertexLocal( s, tOld[1] ) - editVertexLocal( s, tOld[0] ),
				editVertexLocal( s, tOld[2] ) - editVertexLocal( s, tOld[0] ) );
			const bool reverse = Vector3::dotproduct( loopN, oldN ) < 0.0f;
			Triangle n1, n2;
			if ( !reverse ) {
				n1 = Triangle( quint16( c ), quint16( a ), quint16( d ) );
				n2 = Triangle( quint16( c ), quint16( d ), quint16( b ) );
			} else {
				n1 = Triangle( quint16( d ), quint16( a ), quint16( c ) );
				n2 = Triangle( quint16( b ), quint16( d ), quint16( c ) );
			}
			rewrites.append( qMakePair( q.tA, n1 ) );
			rewrites.append( qMakePair( q.tB, n2 ) );
		}
		// one undo step per shape: without the macro, Ctrl+Z restored the
		// marks but left the flipped triangles until a second Ctrl+Z
		const bool macro = !rewrites.isEmpty() && model->undoStack;
		if ( macro )
			model->undoStack->beginMacro( tr( "Triangulate" ) );
		if ( !rewrites.isEmpty() ) {
			nifSnapshotOp( model, tr( "Triangulate" ), [&]() {
				for ( const auto & rw : std::as_const( rewrites ) )
					model->set<Triangle>( model->getIndex( iTris, rw.first ), rw.second );
				model->dataChanged( QModelIndex( iShape ), QModelIndex( iShape ) );
			} );
		}
		setQuadMarks( sb, marks, tr( "Triangulate" ) );
		if ( macro )
			model->undoStack->endMacro();
		split += quads.size();
	}
	emit gizmoStatus( split > 0
		? tr( "Triangulate: %1 quad(s) split back to triangles" ).arg( split )
		: tr( "Triangulate: no quads in the selection" ) );
	if ( split > 0 && armPanel && model->undoStack ) {
		// Blender-style adjust-last-operation panel: switch the quad method live
		lastOpExRerun = [this]( const QVector<TlOpParam> & ps ) {
			triangulateSelection( int( ps.value( 0 ).value + 0.5 ), false );
		};
		QVector<TlOpParam> ps( 1 );
		ps[0].label = tr( "Quad Method" );
		ps[0].type = TlOpParam::Enum;
		ps[0].value = diagonalMode;
		ps[0].enumNames = QStringList()
			<< tr( "Keep Diagonals" ) << tr( "Beauty (max-min angle)" )
			<< tr( "Shortest Diagonal" ) << tr( "Longest Diagonal" );
		armOperatorPanelEx( tr( "Triangulate Faces" ), ps,
			model->undoStack->index() - undoBase, seed );
	}
	update();
}

// ---------------------------------------------------------------------------
// Split (Y) / Rip (V) — Blender-style in-place detachment

void GLView::splitSelection()
{
	if ( !model || !editMode || pickedElems.isEmpty() ) {
		emit gizmoStatus( tr( "Split needs a selection in edit mode" ) );
		return;
	}
	QHash<int, QSet<int>> selVertsH = pickedVertexRefs();
	QHash<int, QSet<int>> selFacesH;
	for ( const auto & pe : pickedElems )
		if ( pe.type == 3 && pe.shapeBlock >= 0 )
			selFacesH[pe.shapeBlock].insert( pe.e0 );
	QSet<int> shapeSet;
	for ( int k : selVertsH.keys() )
		shapeSet.insert( k );
	for ( int k : selFacesH.keys() )
		shapeSet.insert( k );

	int totalDup = 0;
	QVector<QPair<int, QHash<int, int>>> remapsByShape;
	const bool macroU = ( model->undoStack != nullptr );
	if ( macroU )
		model->undoStack->beginMacro( tr( "Split" ) );
	for ( int sb : shapeSet ) {
		QModelIndex iShape = model->getBlockIndex( sb );
		if ( !model->blockInherits( iShape, "BSTriShape" ) )
			continue;
		QModelIndex iVD = model->getIndex( iShape, "Vertex Data" );
		QModelIndex iTris = model->getIndex( iShape, "Triangles" );
		if ( !iVD.isValid() || !iTris.isValid() )
			continue;
		const int nT = model->get<int>( iShape, "Num Triangles" );
		const int nV = model->get<int>( iShape, "Num Vertices" );
		const QSet<int> & sv = selVertsH.value( sb );
		const QSet<int> & sf = selFacesH.value( sb );

		// region faces: explicit face picks, or faces fully covered by verts
		QSet<int> region = sf;
		QVector<Triangle> tris( nT );
		for ( int t = 0; t < nT; t++ ) {
			tris[t] = model->get<Triangle>( model->getIndex( iTris, t ) );
			if ( !region.contains( t ) && !sv.isEmpty()
				&& sv.contains( tris[t][0] ) && sv.contains( tris[t][1] ) && sv.contains( tris[t][2] ) )
				region.insert( t );
		}
		if ( region.isEmpty() || region.size() == nT )
			continue;	// nothing selected here, or everything (no boundary)

		// boundary verts: used by region AND non-region faces
		QSet<int> regionVerts, outsideVerts;
		for ( int t = 0; t < nT; t++ ) {
			const Triangle & tr = tris.at( t );
			if ( tr[0] == tr[1] || tr[1] == tr[2] || tr[0] == tr[2] )
				continue;
			for ( int c = 0; c < 3; c++ )
				( region.contains( t ) ? regionVerts : outsideVerts ).insert( tr[c] );
		}
		QVector<int> dupList;
		for ( int v : regionVerts )
			if ( outsideVerts.contains( v ) )
				dupList.append( v );
		if ( dupList.isEmpty() )
			continue;	// already detached
		std::sort( dupList.begin(), dupList.end() );
		if ( nV + dupList.size() > 0xFFFF ) {
			emit gizmoStatus( tr( "Split: would exceed the 65,535-vertex limit" ) );
			continue;
		}
		QHash<int, int> vremap;
		for ( int i = 0; i < dupList.size(); i++ )
			vremap.insert( dupList.at( i ), nV + i );
		QVector<int> regionList( region.constBegin(), region.constEnd() );
		std::sort( regionList.begin(), regionList.end() );

		const QPersistentModelIndex pShape( iShape );
		auto applySplit = [this, pShape, dupList, vremap, regionList, nV]() {
			QModelIndex iS( pShape );
			if ( !iS.isValid() )
				return;
			model->setState( BaseModel::Processing );
			QModelIndex iVD2 = model->getIndex( iS, "Vertex Data" );
			QModelIndex iT2 = model->getIndex( iS, "Triangles" );
			const int nT2 = model->get<int>( iS, "Num Triangles" );
			const int ds = model->get<int>( iS, "Data Size" );
			const int stride = ( nV > 0 ) ? ( ds - nT2 * 6 ) / nV : 0;
			model->set<int>( iS, "Num Vertices", nV + dupList.size() );
			model->updateArraySize( iVD2 );
			for ( int i = 0; i < dupList.size(); i++ )
				tlCopyItemValues( model, model->getIndex( iVD2, dupList.at( i ) ),
					model->getIndex( iVD2, nV + i ) );
			for ( int t : regionList ) {
				Triangle tr = model->get<Triangle>( model->getIndex( iT2, t ) );
				for ( int c = 0; c < 3; c++ )
					if ( vremap.contains( tr[c] ) )
						tr[c] = quint16( vremap.value( tr[c] ) );
				model->set<Triangle>( model->getIndex( iT2, t ), tr );
			}
			if ( stride > 0 )
				model->set<int>( iS, "Data Size",
					int( nV + dupList.size() ) * stride + nT2 * 6 );
			model->restoreState();
			model->dataChanged( QModelIndex( iS ), QModelIndex( iS ) );
		};
		if ( model->undoStack )
			model->undoStack->push( new TlShapeStateCommand( model, iShape, tr( "Split" ), applySplit ) );
		else
			applySplit();
		remapsByShape.append( qMakePair( sb, vremap ) );
		totalDup += dupList.size();
	}
	if ( macroU )
		model->undoStack->endMacro();

	if ( totalDup == 0 ) {
		emit gizmoStatus( tr( "Split: the selection shares no boundary with the rest of the mesh" ) );
		return;
	}
	// the selection follows the split-off side: boundary vertex/edge picks
	// move onto the duplicates (face indices are unchanged)
	for ( PickedElement & pe : pickedElems ) {
		for ( const auto & pr : std::as_const( remapsByShape ) ) {
			if ( pe.shapeBlock != pr.first )
				continue;
			if ( pe.type == 1 && pr.second.contains( pe.e0 ) ) {
				pe.e0 = pr.second.value( pe.e0 );
			} else if ( pe.type == 2 ) {
				if ( pr.second.contains( pe.e0 ) )
					pe.e0 = pr.second.value( pe.e0 );
				if ( pr.second.contains( pe.e1 ) )
					pe.e1 = pr.second.value( pe.e1 );
			}
		}
	}
	modelChanged();
	emit gizmoStatus( tr( "Split: %1 boundary vert(s) duplicated — the selection is the detached part" )
		.arg( totalDup ) );
	update();
}

void GLView::ripSelection()
{
	if ( !model || !editMode ) {
		emit gizmoStatus( tr( "Rip needs edit mode" ) );
		return;
	}
	auto ekey = []( int a, int b ) {
		if ( a > b ) std::swap( a, b );
		return ( quint64( quint32( a ) ) << 32 ) | quint32( b );
	};
	// the edge path (one mesh per rip in v1)
	int sb = -1;
	QSet<quint64> pathEdges;
	for ( const PickedElement & pe : std::as_const( pickedElems ) ) {
		if ( pe.type != 2 )
			continue;
		if ( sb >= 0 && pe.shapeBlock != sb ) {
			emit gizmoStatus( tr( "Rip: one mesh per rip" ) );
			return;
		}
		sb = pe.shapeBlock;
		pathEdges.insert( ekey( pe.e0, pe.e1 ) );
	}
	if ( sb < 0 || pathEdges.isEmpty() ) {
		emit gizmoStatus( tr( "Rip: select an edge path in edge mode" ) );
		return;
	}
	Shape * s = shapeForBlock( sb );
	QModelIndex iShape = model->getBlockIndex( sb );
	if ( !s || !model->blockInherits( iShape, "BSTriShape" ) ) {
		emit gizmoStatus( tr( "Rip is supported on FO4 (BSTriShape) meshes only" ) );
		return;
	}
	const int nV = s->verts.size();
	const int nT = s->triangles.size();
	auto degenerate = []( const Triangle & t ) {
		return t[0] == t[1] || t[1] == t[2] || t[0] == t[2];
	};

	// validation: interior manifold path, no branches
	const QHash<quint64, TlEdgeTris> adj = tlBuildEdgeTris( s );
	for ( quint64 k : std::as_const( pathEdges ) ) {
		if ( adj.value( k ).n != 2 ) {
			emit gizmoStatus( tr( "Rip: the path must run through interior manifold edges" ) );
			return;
		}
	}
	QHash<int, int> degree;
	for ( quint64 k : std::as_const( pathEdges ) ) {
		degree[int( k >> 32 )]++;
		degree[int( k & 0xFFFFFFFFu )]++;
	}
	for ( auto it = degree.constBegin(); it != degree.constEnd(); ++it ) {
		if ( it.value() > 2 ) {
			emit gizmoStatus( tr( "Rip: branching paths are not supported" ) );
			return;
		}
	}

	// seed: the path-adjacent face whose center is screen-closest to the
	// cursor — that side follows the mouse (Blender)
	const QPointF cur( mapFromGlobal( QCursor::pos() ) );
	Transform wt = shapeRenderTrans( s );
	float bestD = 1.0e30f;
	int seedFace = -1;
	for ( quint64 k : std::as_const( pathEdges ) ) {
		const TlEdgeTris et = adj.value( k );
		for ( int f : { et.t0, et.t1 } ) {
			if ( f < 0 || f >= nT )
				continue;
			const Triangle & tr = s->triangles.at( f );
			Vector3 c = ( wt * editVertexLocal( s, tr[0] ) + wt * editVertexLocal( s, tr[1] )
				+ wt * editVertexLocal( s, tr[2] ) ) / 3.0f;
			QPointF sp;
			if ( !worldToScreen( c, sp ) )
				continue;
			const float d = float( std::hypot( sp.x() - cur.x(), sp.y() - cur.y() ) );
			if ( d < bestD ) {
				bestD = d;
				seedFace = f;
			}
		}
	}
	if ( seedFace < 0 ) {
		emit gizmoStatus( tr( "Rip: could not resolve the rip side" ) );
		return;
	}

	// per interior path vertex, split the incident-face fan into the arcs on
	// either side of the path (components not crossing path edges)
	QHash<int, QVector<int>> vertFaces;
	for ( int t = 0; t < nT; t++ ) {
		const Triangle & tr = s->triangles.at( t );
		if ( degenerate( tr ) )
			continue;
		for ( int c = 0; c < 3; c++ )
			if ( degree.value( tr[c], 0 ) == 2 )	// interior path verts only
				vertFaces[tr[c]].append( t );
	}
	struct VertArcs { int v; QVector<QSet<int>> comps; };
	QVector<VertArcs> arcs;
	for ( auto it = vertFaces.constBegin(); it != vertFaces.constEnd(); ++it ) {
		const int v = it.key();
		const QVector<int> & fl = it.value();
		QVector<int> par( fl.size() );
		for ( int i = 0; i < fl.size(); i++ )
			par[i] = i;
		// faces at v sharing a NON-path edge (v, o) union into one arc
		QHash<int, QVector<int>> byOther;
		for ( int i = 0; i < fl.size(); i++ ) {
			const Triangle & tr = s->triangles.at( fl.at( i ) );
			for ( int c = 0; c < 3; c++ )
				if ( tr[c] != v )
					byOther[tr[c]].append( i );
		}
		for ( auto ot = byOther.constBegin(); ot != byOther.constEnd(); ++ot ) {
			if ( pathEdges.contains( ekey( v, ot.key() ) ) )
				continue;
			for ( int i = 1; i < ot.value().size(); i++ ) {
				int ra = tlFindRoot( par, ot.value().at( 0 ) );
				int rb = tlFindRoot( par, ot.value().at( i ) );
				if ( ra != rb )
					par[std::max( ra, rb )] = std::min( ra, rb );
			}
		}
		QHash<int, QSet<int>> comps;
		for ( int i = 0; i < fl.size(); i++ )
			comps[tlFindRoot( par, i )].insert( fl.at( i ) );
		if ( comps.size() < 2 )
			continue;	// fan not split here (shouldn't happen mid-path)
		VertArcs va;
		va.v = v;
		for ( auto ct = comps.constBegin(); ct != comps.constEnd(); ++ct )
			va.comps.append( ct.value() );
		arcs.append( va );
	}
	if ( arcs.isEmpty() ) {
		emit gizmoStatus( tr( "Rip: select a path of at least two edges (interior verts rip)" ) );
		return;
	}

	// flood the moving side from the seed through overlapping arcs
	QSet<int> moveFaces;
	moveFaces.insert( seedFace );
	bool changed = true;
	while ( changed ) {
		changed = false;
		for ( const VertArcs & va : std::as_const( arcs ) ) {
			for ( const QSet<int> & comp : va.comps ) {
				bool touch = false;
				for ( int f : comp )
					if ( moveFaces.contains( f ) ) {
						touch = true;
						break;
					}
				if ( !touch )
					continue;
				for ( int f : comp )
					if ( !moveFaces.contains( f ) ) {
						moveFaces.insert( f );
						changed = true;
					}
			}
		}
	}

	// rip verts: interior path verts with arcs on BOTH sides
	QVector<int> dupList;
	for ( const VertArcs & va : std::as_const( arcs ) ) {
		bool hasMove = false, hasStay = false;
		for ( const QSet<int> & comp : va.comps ) {
			bool m = false;
			for ( int f : comp )
				if ( moveFaces.contains( f ) ) {
					m = true;
					break;
				}
			( m ? hasMove : hasStay ) = true;
		}
		if ( hasMove && hasStay )
			dupList.append( va.v );
	}
	if ( dupList.isEmpty() ) {
		emit gizmoStatus( tr( "Rip: nothing to rip here" ) );
		return;
	}
	std::sort( dupList.begin(), dupList.end() );
	if ( nV + dupList.size() > 0xFFFF ) {
		emit gizmoStatus( tr( "Rip: would exceed the 65,535-vertex limit" ) );
		return;
	}
	QHash<int, int> vremap;
	for ( int i = 0; i < dupList.size(); i++ )
		vremap.insert( dupList.at( i ), nV + i );

	// move-side triangles that touch a ripped vert re-point onto the copies
	QVector<QPair<int, Triangle>> repoint;
	for ( int f : std::as_const( moveFaces ) ) {
		if ( f < 0 || f >= nT )
			continue;
		Triangle tr = s->triangles.at( f );
		bool ch = false;
		for ( int c = 0; c < 3; c++ ) {
			if ( vremap.contains( tr[c] ) ) {
				tr[c] = quint16( vremap.value( tr[c] ) );
				ch = true;
			}
		}
		if ( ch )
			repoint.append( qMakePair( f, tr ) );
	}

	const QPersistentModelIndex pShape( iShape );
	auto applyRip = [this, pShape, dupList, repoint, nV]() {
		QModelIndex iS( pShape );
		if ( !iS.isValid() )
			return;
		model->setState( BaseModel::Processing );
		QModelIndex iVD2 = model->getIndex( iS, "Vertex Data" );
		QModelIndex iT2 = model->getIndex( iS, "Triangles" );
		const int nT2 = model->get<int>( iS, "Num Triangles" );
		const int ds = model->get<int>( iS, "Data Size" );
		const int stride = ( nV > 0 ) ? ( ds - nT2 * 6 ) / nV : 0;
		model->set<int>( iS, "Num Vertices", nV + dupList.size() );
		model->updateArraySize( iVD2 );
		for ( int i = 0; i < dupList.size(); i++ )
			tlCopyItemValues( model, model->getIndex( iVD2, dupList.at( i ) ),
				model->getIndex( iVD2, nV + i ) );
		for ( const auto & rp : repoint )
			model->set<Triangle>( model->getIndex( iT2, rp.first ), rp.second );
		if ( stride > 0 )
			model->set<int>( iS, "Data Size",
				int( nV + dupList.size() ) * stride + nT2 * 6 );
		model->restoreState();
		model->dataChanged( QModelIndex( iS ), QModelIndex( iS ) );
	};
	if ( model->undoStack )
		model->undoStack->push( new TlShapeStateCommand( model, iShape, tr( "Rip" ), applyRip ) );
	else
		applyRip();

	// select the ripped copies and start the chained move (Blender: the
	// ripped side follows the mouse; Esc keeps it coincident)
	pickedElems.clear();
	for ( int v : std::as_const( dupList ) ) {
		PickedElement pe;
		pe.shapeBlock = sb;
		pe.type = 1;
		pe.e0 = vremap.value( v );
		pe.worldPos = wt * editVertexLocal( s, v );
		pe.wA = pe.wB = pe.wC = pe.worldPos;
		pickedElems.append( pe );
	}
	pickMode |= 1;
	modelChanged();
	gizmoBeginElement( 1 );
	emit gizmoStatus( tr( "Rip: %1 vert(s) ripped — move the ripped side, Esc keeps it in place" )
		.arg( dupList.size() ) );
}

void GLView::bevelSelection( float width, bool armPanel )
{
	// Bevel via rip + offset + bridge: rip the edge path, push both rows half the width into their own side's
	// surface plane, and bridge the slit with a marked-quad strip.
	if ( !model || !editMode ) {
		emit gizmoStatus( tr( "Bevel needs edit mode" ) );
		return;
	}
	auto ekey = []( int a, int b ) {
		if ( a > b ) std::swap( a, b );
		return ( quint64( quint32( a ) ) << 32 ) | quint32( b );
	};
	const QVector<PickedElement> seed = pickedElems;
	int sb = -1;
	QSet<quint64> pathEdges;
	for ( const PickedElement & pe : std::as_const( pickedElems ) ) {
		if ( pe.type != 2 )
			continue;
		if ( sb >= 0 && pe.shapeBlock != sb ) {
			emit gizmoStatus( tr( "Bevel: one mesh per bevel" ) );
			return;
		}
		sb = pe.shapeBlock;
		pathEdges.insert( ekey( pe.e0, pe.e1 ) );
	}
	if ( sb < 0 || pathEdges.isEmpty() ) {
		// vertex-mode fallback (Blender lets a vertex loop bevel too): use
		// the mesh edges whose BOTH endpoints are selected verts. The chain
		// guards below still enforce a clean, unbranched path.
		QHash<int, QSet<int>> selVertsByShape;
		for ( const PickedElement & pe : std::as_const( pickedElems ) )
			if ( pe.type == 1 )
				selVertsByShape[pe.shapeBlock].insert( pe.e0 );
		if ( selVertsByShape.size() == 1 ) {
			sb = selVertsByShape.constBegin().key();
			const QSet<int> & sv = selVertsByShape.constBegin().value();
			if ( Shape * vs = shapeForBlock( sb ) ) {
				for ( const Triangle & t : std::as_const( vs->triangles ) ) {
					for ( int e = 0; e < 3; e++ ) {
						const int a = t[e], b = t[( e + 1 ) % 3];
						if ( a != b && sv.contains( a ) && sv.contains( b ) )
							pathEdges.insert( ekey( a, b ) );
					}
				}
			}
		}
	}
	if ( sb < 0 || pathEdges.isEmpty() ) {
		emit gizmoStatus( tr( "Bevel: select an edge path (edge mode, or a vertex run in vertex mode)" ) );
		return;
	}
	Shape * s = shapeForBlock( sb );
	QModelIndex iShape = model->getBlockIndex( sb );
	if ( !s || !model->blockInherits( iShape, "BSTriShape" ) ) {
		emit gizmoStatus( tr( "Bevel is supported on FO4 (BSTriShape) meshes only" ) );
		return;
	}
	const int nV = s->verts.size();
	const int nT = s->triangles.size();
	auto degenerate = []( const Triangle & t ) {
		return t[0] == t[1] || t[1] == t[2] || t[0] == t[2];
	};

	const QHash<quint64, TlEdgeTris> adj = tlBuildEdgeTris( s );
	for ( quint64 k : std::as_const( pathEdges ) ) {
		if ( adj.value( k ).n != 2 ) {
			emit gizmoStatus( tr( "Bevel: the path must run through interior manifold edges" ) );
			return;
		}
	}
	QHash<int, int> degree;
	for ( quint64 k : std::as_const( pathEdges ) ) {
		degree[int( k >> 32 )]++;
		degree[int( k & 0xFFFFFFFFu )]++;
	}
	QHash<int, QVector<int>> nbr;
	for ( quint64 k : std::as_const( pathEdges ) ) {
		const int a = int( k >> 32 ), b = int( k & 0xFFFFFFFFu );
		nbr[a].append( b );
		nbr[b].append( a );
	}
	for ( auto it = degree.constBegin(); it != degree.constEnd(); ++it ) {
		if ( it.value() > 2 ) {
			emit gizmoStatus( tr( "Bevel: branching paths are not supported" ) );
			return;
		}
	}

	// ordered chain walk (open: endpoint to endpoint; closed: full ring)
	bool closed = true;
	int start = -1;
	for ( auto it = degree.constBegin(); it != degree.constEnd(); ++it ) {
		if ( it.value() == 1 ) {
			start = it.key();
			closed = false;
			break;
		}
	}
	if ( start < 0 )
		start = int( *pathEdges.constBegin() >> 32 );
	QVector<int> chain;
	{
		int prev = -1, cur = start;
		chain.append( cur );
		while ( chain.size() <= pathEdges.size() + 1 ) {
			int nxt = -1;
			for ( int cand : nbr.value( cur ) )
				if ( cand != prev ) {
					nxt = cand;
					break;
				}
			if ( nxt < 0 || ( closed && nxt == start ) )
				break;
			chain.append( nxt );
			prev = cur;
			cur = nxt;
		}
	}
	const int expected = closed ? pathEdges.size() : pathEdges.size() + 1;
	if ( chain.size() != expected ) {
		emit gizmoStatus( tr( "Bevel: the selected edges must form one connected path" ) );
		return;
	}
	// interior verts, in chain order (closed loop: every vert)
	QVector<int> interior;
	QVector<int> chainPos;	// interior[i]'s index in chain
	for ( int ci = 0; ci < chain.size(); ci++ ) {
		if ( degree.value( chain.at( ci ), 0 ) == 2 ) {
			interior.append( chain.at( ci ) );
			chainPos.append( ci );
		}
	}
	if ( interior.isEmpty() ) {
		emit gizmoStatus( tr( "Bevel: select a path of at least two edges (interior verts bevel)" ) );
		return;
	}
	if ( nV + interior.size() > 0xFFFF ) {
		emit gizmoStatus( tr( "Bevel: would exceed the 65,535-vertex limit" ) );
		return;
	}

	// per interior vertex, the incident-face fan splits into side arcs
	QHash<int, QVector<int>> vertFaces;
	for ( int t = 0; t < nT; t++ ) {
		const Triangle & tr = s->triangles.at( t );
		if ( degenerate( tr ) )
			continue;
		for ( int c = 0; c < 3; c++ )
			if ( degree.value( tr[c], 0 ) == 2 )
				vertFaces[tr[c]].append( t );
	}
	struct VertArcs { int v; QVector<QSet<int>> comps; };
	QVector<VertArcs> arcs;
	for ( auto it = vertFaces.constBegin(); it != vertFaces.constEnd(); ++it ) {
		const int v = it.key();
		const QVector<int> & fl = it.value();
		QVector<int> par( fl.size() );
		for ( int i = 0; i < fl.size(); i++ )
			par[i] = i;
		QHash<int, QVector<int>> byOther;
		for ( int i = 0; i < fl.size(); i++ ) {
			const Triangle & tr = s->triangles.at( fl.at( i ) );
			for ( int c = 0; c < 3; c++ )
				if ( tr[c] != v )
					byOther[tr[c]].append( i );
		}
		for ( auto ot = byOther.constBegin(); ot != byOther.constEnd(); ++ot ) {
			if ( pathEdges.contains( ekey( v, ot.key() ) ) )
				continue;
			for ( int i = 1; i < ot.value().size(); i++ ) {
				int ra = tlFindRoot( par, ot.value().at( 0 ) );
				int rb = tlFindRoot( par, ot.value().at( i ) );
				if ( ra != rb )
					par[std::max( ra, rb )] = std::min( ra, rb );
			}
		}
		QHash<int, QSet<int>> comps;
		for ( int i = 0; i < fl.size(); i++ )
			comps[tlFindRoot( par, i )].insert( fl.at( i ) );
		if ( comps.size() < 2 )
			continue;
		VertArcs va;
		va.v = v;
		for ( auto ct = comps.constBegin(); ct != comps.constEnd(); ++ct )
			va.comps.append( ct.value() );
		arcs.append( va );
	}

	// flood both sides from the two faces of the first path edge
	auto flood = [&arcs]( int seedFace ) {
		QSet<int> fs;
		fs.insert( seedFace );
		bool changed = true;
		while ( changed ) {
			changed = false;
			for ( const VertArcs & va : std::as_const( arcs ) ) {
				for ( const QSet<int> & comp : va.comps ) {
					bool touch = false;
					for ( int f : comp )
						if ( fs.contains( f ) ) {
							touch = true;
							break;
						}
					if ( !touch )
						continue;
					for ( int f : comp )
						if ( !fs.contains( f ) ) {
							fs.insert( f );
							changed = true;
						}
				}
			}
		}
		return fs;
	};
	const TlEdgeTris eSeed = adj.value( ekey( chain.at( 0 ), chain.at( 1 ) ) );
	QSet<int> sideA = flood( eSeed.t0 );
	QSet<int> sideB = flood( eSeed.t1 );
	if ( sideA.intersects( sideB ) ) {
		emit gizmoStatus( tr( "Bevel: the two sides of the path connect — cannot bevel here" ) );
		return;
	}

	// default width: a quarter of the average path edge length
	if ( width < 0.0f ) {
		float len = 0.0f;
		for ( quint64 k : std::as_const( pathEdges ) )
			len += ( s->verts.at( int( k >> 32 ) ) - s->verts.at( int( k & 0xFFFFFFFFu ) ) ).length();
		width = 0.25f * len / float( pathEdges.size() );
	}

	// offsets: each row moves half the width into its own side's surface
	// plane, perpendicular to the local path direction (centroid-based side
	// direction — a v1 approximation of Blender's edge-slide directions)
	QHash<int, int> vremap;
	for ( int i = 0; i < interior.size(); i++ )
		vremap.insert( interior.at( i ), nV + i );
	QVector<Vector3> offA( interior.size() ), offB( interior.size() );
	for ( int i = 0; i < interior.size(); i++ ) {
		const int v = interior.at( i );
		const int ci = chainPos.at( i );
		const int vPrev = chain.at( ( ci - 1 + chain.size() ) % chain.size() );
		const int vNext = chain.at( ( ci + 1 ) % chain.size() );
		const Vector3 p = s->verts.at( v );
		Vector3 pathDir = s->verts.at( vNext ) - s->verts.at( vPrev );
		if ( pathDir.squaredLength() > 1.0e-12f )
			pathDir.normalize();
		auto sideDir = [&]( const QSet<int> & side ) {
			Vector3 acc;
			int cnt = 0;
			for ( int f : vertFaces.value( v ) ) {
				if ( !side.contains( f ) )
					continue;
				const Triangle & tr = s->triangles.at( f );
				const Vector3 c = ( s->verts.at( tr[0] ) + s->verts.at( tr[1] )
					+ s->verts.at( tr[2] ) ) / 3.0f;
				acc += c - p;
				cnt++;
			}
			if ( cnt == 0 )
				return Vector3();
			acc = acc / float( cnt );
			acc -= pathDir * Vector3::dotproduct( acc, pathDir );
			if ( acc.squaredLength() > 1.0e-12f )
				acc.normalize();
			return acc;
		};
		offA[i] = p + sideDir( sideA ) * ( width * 0.5f );
		offB[i] = p + sideDir( sideB ) * ( width * 0.5f );
	}

	// side B faces touching an interior vert re-point onto the copies
	QVector<QPair<int, Triangle>> repoint;
	for ( int f : std::as_const( sideB ) ) {
		if ( f < 0 || f >= nT )
			continue;
		Triangle tr = s->triangles.at( f );
		bool ch = false;
		for ( int c = 0; c < 3; c++ ) {
			if ( vremap.contains( tr[c] ) ) {
				tr[c] = quint16( vremap.value( tr[c] ) );
				ch = true;
			}
		}
		if ( ch )
			repoint.append( qMakePair( f, tr ) );
	}

	// bridge the slit with a quad strip (+ end triangles on an open chain)
	QVector<Triangle> fill;
	QSet<quint64> stripDiags;
	auto addQuad = [&]( int a0, int a1, int b1, int b0 ) {
		// quad loop a0 -> a1 -> b1 -> b0, diagonal a0-b1
		fill.append( Triangle( quint16( a0 ), quint16( a1 ), quint16( b1 ) ) );
		fill.append( Triangle( quint16( a0 ), quint16( b1 ), quint16( b0 ) ) );
		stripDiags.insert( ekey( a0, b1 ) );
	};
	for ( int i = 0; i + 1 < interior.size(); i++ ) {
		if ( chainPos.at( i + 1 ) != chainPos.at( i ) + 1 )
			continue;	// not chain-adjacent (cannot happen on a valid path)
		addQuad( interior.at( i ), interior.at( i + 1 ),
			vremap.value( interior.at( i + 1 ) ), vremap.value( interior.at( i ) ) );
	}
	if ( closed ) {
		addQuad( interior.constLast(), interior.constFirst(),
			vremap.value( interior.constFirst() ), vremap.value( interior.constLast() ) );
	} else {
		// taper triangles into the welded endpoints
		fill.append( Triangle( quint16( chain.constFirst() ),
			quint16( interior.constFirst() ), quint16( vremap.value( interior.constFirst() ) ) ) );
		fill.append( Triangle( quint16( chain.constLast() ),
			quint16( vremap.value( interior.constLast() ) ), quint16( interior.constLast() ) ) );
	}

	// winding: one decision for the whole strip, from the surface normal of
	// side A around the path vs the first quad's normal at offset positions
	{
		Vector3 surfN;
		for ( int f : std::as_const( sideA ) ) {
			if ( f < 0 || f >= nT )
				continue;
			const Triangle & tr = s->triangles.at( f );
			surfN += Vector3::crossproduct( s->verts.at( tr[1] ) - s->verts.at( tr[0] ),
				s->verts.at( tr[2] ) - s->verts.at( tr[0] ) );
		}
		auto posOf = [&]( int v ) {
			for ( int i = 0; i < interior.size(); i++ ) {
				if ( interior.at( i ) == v )
					return offA.at( i );
				if ( vremap.value( interior.at( i ), -1 ) == v )
					return offB.at( i );
			}
			return s->verts.at( v );
		};
		if ( !fill.isEmpty() ) {
			const Triangle & f0 = fill.constFirst();
			const Vector3 n0 = Vector3::crossproduct( posOf( f0[1] ) - posOf( f0[0] ),
				posOf( f0[2] ) - posOf( f0[0] ) );
			if ( Vector3::dotproduct( n0, surfN ) < 0.0f ) {
				for ( Triangle & tr : fill )
					std::swap( tr[1], tr[2] );
			}
		}
	}

	// apply in place; strip diagonals recorded as quad marks in the macro
	const QPersistentModelIndex pShape( iShape );
	const QVector<int> interiorCopy = interior;
	auto applyBevel = [this, pShape, interiorCopy, offA, offB, repoint, fill, nV]() {
		QModelIndex iS( pShape );
		if ( !iS.isValid() )
			return;
		model->setState( BaseModel::Processing );
		QModelIndex iVD2 = model->getIndex( iS, "Vertex Data" );
		QModelIndex iT2 = model->getIndex( iS, "Triangles" );
		const int nT2 = model->get<int>( iS, "Num Triangles" );
		const int ds = model->get<int>( iS, "Data Size" );
		const int stride = ( nV > 0 ) ? ( ds - nT2 * 6 ) / nV : 0;
		model->set<int>( iS, "Num Vertices", nV + interiorCopy.size() );
		model->updateArraySize( iVD2 );
		for ( int i = 0; i < interiorCopy.size(); i++ ) {
			tlCopyItemValues( model, model->getIndex( iVD2, interiorCopy.at( i ) ),
				model->getIndex( iVD2, nV + i ) );
			tlSetVertexLocal( model, iS, nV + i, offB.at( i ) );
			tlSetVertexLocal( model, iS, interiorCopy.at( i ), offA.at( i ) );
		}
		for ( const auto & rp : repoint )
			model->set<Triangle>( model->getIndex( iT2, rp.first ), rp.second );
		model->set<int>( iS, "Num Triangles", nT2 + fill.size() );
		model->updateArraySize( iT2 );
		for ( int i = 0; i < fill.size(); i++ )
			model->set<Triangle>( model->getIndex( iT2, nT2 + i ), fill.at( i ) );
		if ( stride > 0 )
			model->set<int>( iS, "Data Size",
				int( nV + interiorCopy.size() ) * stride + ( nT2 + fill.size() ) * 6 );
		QSet<int> touched;
		for ( int i = 0; i < interiorCopy.size(); i++ )
			touched << interiorCopy.at( i ) << ( nV + i );
		for ( const Triangle & tr : fill )
			touched << tr[0] << tr[1] << tr[2];
		tlRecalcNormalsSubset( model, iS, touched );
		tlUpdateBounds( model, iS );
		model->restoreState();
		model->dataChanged( QModelIndex( iS ), QModelIndex( iS ) );
	};

	// marks: keep valid old marks that don't touch the beveled path (side B
	// edges were re-pointed), add the strip's diagonals
	QSet<quint64> newMarks;
	{
		const QSet<quint64> oldMarks = quadMarksFor( sb );
		QSet<int> pathVerts( degree.keyBegin(), degree.keyEnd() );
		for ( quint64 k : oldMarks ) {
			if ( !pathVerts.contains( int( k >> 32 ) )
				&& !pathVerts.contains( int( k & 0xFFFFFFFFu ) ) )
				newMarks.insert( k );
		}
		newMarks |= stripDiags;
	}
	if ( model->undoStack ) {
		model->undoStack->beginMacro( tr( "Bevel" ) );
		model->undoStack->push( new TlShapeStateCommand( model, iShape, tr( "Bevel" ), applyBevel ) );
		setQuadMarks( sb, newMarks, tr( "Bevel" ), nV + interior.size() );
		model->undoStack->endMacro();
	} else {
		applyBevel();
	}
	pickedElems.clear();
	modelChanged();

	if ( armPanel && model->undoStack ) {
		lastOpExRerun = [this]( const QVector<TlOpParam> & ps ) {
			bevelSelection( float( ps.value( 0 ).value ), false );
		};
		QVector<TlOpParam> ps( 1 );
		ps[0].label = tr( "Width" );
		ps[0].type = TlOpParam::Float;
		ps[0].value = width;
		ps[0].mn = 0.0;
		ps[0].mx = 10000.0;
		ps[0].step = 0.05;
		ps[0].decimals = 3;
		armOperatorPanelEx( tr( "Bevel" ), ps, 1, seed );
	}
	emit gizmoStatus( tr( "Bevel: %1 vert(s) beveled into a %2-quad strip" )
		.arg( interior.size() ).arg( fill.size() / 2 ) );
	update();
}

// ---------------------------------------------------------------------------
// Knife (K): Blender-style cut tool. Cut points snap to vertices and edges;
// Enter splits every edge the polyline crosses (arbitrary split position,
// attributes lerped), Esc cancels. Face clicks are waypoints in v1.

void GLView::beginKnife()
{
	if ( !model || !editMode || gizmoMode != 0
		|| riggingWeightPaintMode || vertexPaintMode || segmentPaintMode ) {
		emit gizmoStatus( tr( "Knife needs edit mode" ) );
		return;
	}
	// the knife replaces any armed select gadget
	boxSelecting = false;
	boxSelectDrag = false;
	circleSelecting = false;
	circlePainting = false;
	circleErasing = false;
	knifeActive = true;
	knifePoints.clear();
	knifeHoverValid = knifeProbe( QPointF( mapFromGlobal( QCursor::pos() ) ), knifeHoverPt );
	setCursor( Qt::CrossCursor );
	// the cut points reference vertex indices: any undo-stack activity while
	// the knife is armed (Edit menu Undo, Ctrl+Z with the pointer off the
	// viewport, a spell) can invalidate them, so it cancels the knife
	if ( model->undoStack ) {
		knifeUndoConn = connect( model->undoStack, &QUndoStack::indexChanged,
			this, [this]( int ) {
				if ( knifeActive )
					cancelKnife();
			} );
	}
	emit gizmoStatus( tr( "Knife: LMB place cut points (snaps to verts/edges), MMB orbit, Z cut-through (%1), Enter cut, Esc cancel" )
		.arg( knifeCutThrough ? tr( "on" ) : tr( "off" ) ) );
	update();
}

void GLView::cancelKnife()
{
	disconnect( knifeUndoConn );
	knifeActive = false;
	knifePoints.clear();
	knifeHoverValid = false;
	unsetCursor();
	emit gizmoStatus( tr( "Knife cancelled" ) );
	update();
}

bool GLView::knifeProbe( const QPointF & pos, KnifePoint & kp ) const
{
	kp = KnifePoint();
	if ( !model )
		return false;
	const QSet<int> * only = ( !editShapeBlocks.isEmpty() ) ? &editShapeBlocks : nullptr;
	SceneRayHit hit = raycastScene( pos, -1, only );
	if ( !hit.shape || hit.tri < 0 || hit.tri >= hit.shape->triangles.size() )
		return false;
	Shape * s = hit.shape;
	if ( editHiddenTris.value( s->id() ).contains( hit.tri ) )
		return false;
	const Triangle & t = s->triangles.at( hit.tri );
	if ( t[0] == t[1] || t[1] == t[2] || t[0] == t[2] )
		return false;
	Transform wt = shapeRenderTrans( s );
	Vector3 wv[3];
	QPointF sc[3];
	bool ok[3];
	for ( int i = 0; i < 3; i++ ) {
		wv[i] = wt * editVertexLocal( s, t[i] );
		ok[i] = worldToScreen( wv[i], sc[i] );
	}
	kp.shapeBlock = s->id();

	// vertex snap (Blender: strongest)
	float bestV = 11.0f;
	int vi = -1;
	for ( int i = 0; i < 3; i++ ) {
		if ( !ok[i] )
			continue;
		const float d = float( std::hypot( sc[i].x() - pos.x(), sc[i].y() - pos.y() ) );
		if ( d < bestV ) {
			bestV = d;
			vi = i;
		}
	}
	if ( vi >= 0 ) {
		kp.snapVert = t[vi];
		kp.world = wv[vi];
		kp.screen = sc[vi];
		return true;
	}

	// edge snap
	float bestE = 8.0f;
	int ei = -1;
	float eu = 0.0f;
	for ( int i = 0; i < 3; i++ ) {
		const int j = ( i + 1 ) % 3;
		if ( !ok[i] || !ok[j] )
			continue;
		const QPointF d = sc[j] - sc[i];
		const float len2 = float( d.x() * d.x() + d.y() * d.y() );
		if ( len2 < 1.0e-6f )
			continue;
		float u = float( ( pos.x() - sc[i].x() ) * d.x() + ( pos.y() - sc[i].y() ) * d.y() ) / len2;
		u = std::clamp( u, 0.0f, 1.0f );
		const QPointF c = sc[i] + d * u;
		const float dist = float( std::hypot( c.x() - pos.x(), c.y() - pos.y() ) );
		if ( dist < bestE ) {
			bestE = dist;
			ei = i;
			eu = u;
		}
	}
	if ( ei >= 0 ) {
		const int j = ( ei + 1 ) % 3;
		int a = t[ei], b = t[j];
		float u = std::clamp( eu, 0.02f, 0.98f );
		if ( a > b ) {
			std::swap( a, b );
			u = 1.0f - u;
		}
		kp.edgeA = a;
		kp.edgeB = b;
		kp.edgeT = u;
		kp.world = wt * ( editVertexLocal( s, kp.edgeA ) * ( 1.0f - u )
			+ editVertexLocal( s, kp.edgeB ) * u );
		worldToScreen( kp.world, kp.screen );
		return true;
	}

	// free point on the face: becomes a poked vertex on apply (v2). The
	// barycentrics are clamped slightly inward so the fan cannot degenerate.
	kp.faceTri = hit.tri;
	{
		const Vector3 pa = editVertexLocal( s, t[0] );
		const Vector3 pb = editVertexLocal( s, t[1] );
		const Vector3 pc = editVertexLocal( s, t[2] );
		const Vector3 n = Vector3::crossproduct( pb - pa, pc - pa );
		const float a2 = n.squaredLength();
		if ( a2 > 1.0e-16f ) {
			const Vector3 & p = hit.hitLocal;
			float u = Vector3::dotproduct( Vector3::crossproduct( pc - pb, p - pb ), n ) / a2;
			float v = Vector3::dotproduct( Vector3::crossproduct( pa - pc, p - pc ), n ) / a2;
			float w = 1.0f - u - v;
			u = std::max( u, 0.02f );
			v = std::max( v, 0.02f );
			w = std::max( w, 0.02f );
			const float sum = u + v + w;
			kp.bary = Vector3( u / sum, v / sum, w / sum );
		} else {
			kp.faceTri = -1;
		}
	}
	kp.world = wt * hit.hitLocal;
	worldToScreen( kp.world, kp.screen );
	return true;
}

void GLView::knifeAddPoint( const QPointF & pos )
{
	KnifePoint kp;
	if ( !knifeProbe( pos, kp ) ) {
		emit gizmoStatus( tr( "Knife: click on the edited mesh" ) );
		return;
	}
	// v2: the polyline may run across several edit-session meshes; the cut
	// applies per shape on Enter
	knifePoints.append( kp );
	update();
}

void GLView::knifeToggleCutThrough()
{
	knifeCutThrough = !knifeCutThrough;
	emit gizmoStatus( knifeCutThrough
		? tr( "Knife: cut-through ON (occluded front-facing edges are cut)" )
		: tr( "Knife: cut-through OFF (only visible edges are cut)" ) );
	update();
}

void GLView::knifeApply()
{
	// disarm the undo-stack watcher FIRST: the apply itself pushes commands
	disconnect( knifeUndoConn );
	const QVector<KnifePoint> pts = knifePoints;
	const bool cutThrough = knifeCutThrough;
	knifeActive = false;
	knifePoints.clear();
	knifeHoverValid = false;
	unsetCursor();
	if ( pts.size() < 2 || !model ) {
		emit gizmoStatus( tr( "Knife: place at least two points, then Enter" ) );
		update();
		return;
	}

	// fresh screen positions (the view may have orbited since the clicks)
	QVector<QPointF> scr( pts.size() );
	for ( int i = 0; i < pts.size(); i++ ) {
		if ( !worldToScreen( pts.at( i ).world, scr[i] ) ) {
			emit gizmoStatus( tr( "Knife: a cut point is behind the camera" ) );
			update();
			return;
		}
	}

	// v2: the polyline may span several edit-session meshes; each applies
	// its own cuts, all inside one undo macro
	QSet<int> shapes;
	for ( const KnifePoint & kp : pts )
		shapes.insert( kp.shapeBlock );

	const Vector3 eye = viewTransform().inverted() * Vector3( 0.0f, 0.0f, 0.0f );
	int totalCuts = 0, totalPokes = 0;
	const bool macroU = ( model->undoStack != nullptr );
	if ( macroU )
		model->undoStack->beginMacro( tr( "Knife" ) );
	for ( int sb : std::as_const( shapes ) ) {
		Shape * s = shapeForBlock( sb );
		QModelIndex iShape = model->getBlockIndex( sb );
		if ( !s || !model->blockInherits( iShape, "BSTriShape" ) )
			continue;

		// interior points on this shape become poked vertices (one per tri)
		struct Poke { int tri; Vector3 bary; };
		QVector<Poke> pokes;
		QSet<int> pokedTris;
		for ( const KnifePoint & kp : pts ) {
			if ( kp.shapeBlock != sb || kp.snapVert >= 0 || kp.edgeA >= 0
				|| kp.faceTri < 0 || kp.faceTri >= s->triangles.size() )
				continue;
			if ( pokedTris.contains( kp.faceTri ) )
				continue;	// one poke per triangle (v2)
			pokedTris.insert( kp.faceTri );
			Poke pk;
			pk.tri = kp.faceTri;
			pk.bary = kp.bary;
			pokes.append( pk );
		}

		// cut set: normalized edge key -> split position
		QHash<quint64, float> cuts;
		auto addCut = [&cuts]( int a, int b, float t ) {
			if ( a == b )
				return;
			if ( a > b ) {
				std::swap( a, b );
				t = 1.0f - t;
			}
			const quint64 k = quadEdgeKey( a, b );
			if ( !cuts.contains( k ) )
				cuts.insert( k, std::clamp( t, 0.02f, 0.98f ) );
		};
		for ( const KnifePoint & kp : pts )
			if ( kp.shapeBlock == sb && kp.edgeA >= 0 )
				addCut( kp.edgeA, kp.edgeB, kp.edgeT );

		// candidate edges: unique edges of visible, front-facing triangles
		const QSet<int> hiddenT = editHiddenTris.value( sb );
		Transform wt = shapeRenderTrans( s );
		struct ScrEdge { int a, b; QPointF sa, sb; };
		QVector<ScrEdge> edges;
		{
			QSet<quint64> seen;
			for ( int ti = 0; ti < s->triangles.size(); ti++ ) {
				if ( hiddenT.contains( ti ) )
					continue;
				const Triangle & t = s->triangles.at( ti );
				if ( t[0] == t[1] || t[1] == t[2] || t[0] == t[2] )
					continue;
				const Vector3 w0 = wt * editVertexLocal( s, t[0] );
				const Vector3 w1 = wt * editVertexLocal( s, t[1] );
				const Vector3 w2 = wt * editVertexLocal( s, t[2] );
				Vector3 n = Vector3::crossproduct( w1 - w0, w2 - w0 );
				if ( Vector3::dotproduct( n, eye - ( w0 + w1 + w2 ) / 3.0f ) <= 0.0f )
					continue;	// back-facing: the knife cuts what you see
				for ( int e = 0; e < 3; e++ ) {
					const int a = t[e], b = t[( e + 1 ) % 3];
					const quint64 k = quadEdgeKey( a, b );
					if ( seen.contains( k ) )
						continue;
					seen.insert( k );
					ScrEdge se;
					se.a = std::min( a, b );
					se.b = std::max( a, b );
					QPointF pa, pb;
					if ( !worldToScreen( wt * editVertexLocal( s, se.a ), pa )
						|| !worldToScreen( wt * editVertexLocal( s, se.b ), pb ) )
						continue;
					se.sa = pa;
					se.sb = pb;
					edges.append( se );
				}
			}
		}

		// 2D crossings between the polyline and this shape's edges. With
		// cut-through OFF the crossing itself must be visible: the first
		// thing the ray hits there has to be one of the edge's own faces.
		for ( int i = 0; i + 1 < pts.size(); i++ ) {
			const QPointF p0 = scr.at( i ), p1 = scr.at( i + 1 );
			const QPointF r = p1 - p0;
			for ( const ScrEdge & se : std::as_const( edges ) ) {
				const QPointF q0 = se.sa, q1 = se.sb;
				const QPointF q = q1 - q0;
				const double denom = r.x() * q.y() - r.y() * q.x();
				if ( std::fabs( denom ) < 1.0e-9 )
					continue;
				const QPointF d = q0 - p0;
				const double tSeg = ( d.x() * q.y() - d.y() * q.x() ) / denom;
				const double uEdge = ( d.x() * r.y() - d.y() * r.x() ) / denom;
				if ( tSeg < 0.0 || tSeg > 1.0 || uEdge < 0.02 || uEdge > 0.98 )
					continue;
				if ( !cutThrough ) {
					const QPointF cp = p0 + r * tSeg;
					SceneRayHit oh = raycastScene( cp, -1 );
					if ( !oh.shape || oh.shape->id() != sb
						|| oh.tri < 0 || oh.tri >= oh.shape->triangles.size() )
						continue;
					const Triangle & ot = oh.shape->triangles.at( oh.tri );
					int hitsAB = 0;
					for ( int c = 0; c < 3; c++ )
						hitsAB += int( ot[c] == se.a || ot[c] == se.b );
					if ( hitsAB < 2 )
						continue;	// something else is in front here
				}
				addCut( se.a, se.b, float( uEdge ) );
			}
		}

		if ( cuts.isEmpty() && pokes.isEmpty() )
			continue;
		const int oldNV = model->get<int>( iShape, "Num Vertices" );
		if ( oldNV + cuts.size() + pokes.size() > 0xFFFF ) {
			emit gizmoStatus( tr( "Knife: result would exceed the 65,535-vertex limit" ) );
			continue;
		}

		// apply: poke the interior points (fanning their host triangles),
		// split each cut edge, then re-split the affected triangles exactly
		// like Subdivide does (its splitting is t-agnostic)
		const QPersistentModelIndex pShape( iShape );
		QVector<QPair<quint64, float>> cutList;
		cutList.reserve( cuts.size() );
		for ( auto it = cuts.constBegin(); it != cuts.constEnd(); ++it )
			cutList.append( qMakePair( it.key(), it.value() ) );
		auto applyKnife = [this, pShape, cutList, pokes]() {
			QModelIndex iS( pShape );
			if ( !iS.isValid() )
				return;
			auto ekey = []( int a, int b ) {
				if ( a > b ) std::swap( a, b );
				return ( quint64( quint32( a ) ) << 32 ) | quint32( b );
			};
			QModelIndex iVD = model->getIndex( iS, "Vertex Data" );
			QModelIndex iT = model->getIndex( iS, "Triangles" );
			const int nv = model->get<int>( iS, "Num Vertices" );
			const int nt = model->get<int>( iS, "Num Triangles" );
			const int ds = model->get<int>( iS, "Data Size" );
			const int stride = ( nv > 0 ) ? ( ds - nt * 6 ) / nv : 0;
			// safety net: everything captured at click time must still
			// reference live rows (undo elsewhere could have changed them)
			QVector<QPair<quint64, float>> validCuts;
			validCuts.reserve( cutList.size() );
			for ( const auto & c : cutList ) {
				const int a = int( c.first >> 32 ), b = int( c.first & 0xFFFFFFFFu );
				if ( a >= 0 && b >= 0 && a < nv && b < nv && a != b )
					validCuts.append( c );
			}
			QVector<Poke> validPokes;
			validPokes.reserve( pokes.size() );
			for ( const Poke & pk : pokes )
				if ( pk.tri >= 0 && pk.tri < nt )
					validPokes.append( pk );
			if ( validCuts.isEmpty() && validPokes.isEmpty() )
				return;
			QVector<Triangle> tv( nt );
			for ( int t = 0; t < nt; t++ )
				tv[t] = model->get<Triangle>( model->getIndex( iT, t ) );

			model->setState( BaseModel::Processing );
			model->set<int>( iS, "Num Vertices",
				nv + validPokes.size() + validCuts.size() );
			model->updateArraySize( iVD );
			int nvi = nv;
			QSet<int> touched;
			// pokes first: a new interior vertex fans its host triangle (the
			// fans keep every original edge, so the cut pass runs unchanged)
			QVector<Triangle> tv2;
			tv2.reserve( nt + validPokes.size() * 2 );
			QHash<int, int> pokeVert;
			for ( const Poke & pk : validPokes ) {
				const Triangle & ht = tv.at( pk.tri );
				if ( ht[0] == ht[1] || ht[1] == ht[2] || ht[0] == ht[2] )
					continue;
				tlWriteBaryVertex( model, iS, nvi, ht[0], ht[1], ht[2], pk.bary );
				pokeVert.insert( pk.tri, nvi );
				touched << ht[0] << ht[1] << ht[2] << nvi;
				nvi++;
			}
			for ( int t = 0; t < nt; t++ ) {
				const Triangle & tr = tv.at( t );
				auto pv = pokeVert.constFind( t );
				if ( pv == pokeVert.constEnd() ) {
					tv2.append( tr );
					continue;
				}
				const quint16 p = quint16( pv.value() );
				tv2.append( Triangle( tr[0], tr[1], p ) );
				tv2.append( Triangle( tr[1], tr[2], p ) );
				tv2.append( Triangle( tr[2], tr[0], p ) );
			}
			// midpoint vert per cut edge
			QHash<quint64, int> mid;
			for ( const auto & c : validCuts ) {
				const int a = int( c.first >> 32 ), b = int( c.first & 0xFFFFFFFFu );
				tlWriteLerpVertex( model, iS, nvi, a, b, c.second );
				mid.insert( c.first, nvi++ );
			}
			QVector<Triangle> out;
			out.reserve( tv2.size() * 2 );
			for ( int t = 0; t < tv2.size(); t++ ) {
				const Triangle & tr = tv2.at( t );
				if ( tr[0] == tr[1] || tr[1] == tr[2] || tr[0] == tr[2] ) {
					out.append( tr );
					continue;
				}
				int m[3];
				int count = 0;
				for ( int e = 0; e < 3; e++ ) {
					m[e] = mid.value( ekey( tr[e], tr[( e + 1 ) % 3] ), -1 );
					if ( m[e] >= 0 )
						count++;
				}
				if ( count == 0 ) {
					out.append( tr );
					continue;
				}
				touched << tr[0] << tr[1] << tr[2];
				for ( int e = 0; e < 3; e++ )
					if ( m[e] >= 0 )
						touched << m[e];
				const quint16 a = tr[0], b = tr[1], c = tr[2];
				const int mab = m[0], mbc = m[1], mca = m[2];
				if ( count == 3 ) {
					out.append( Triangle( a, quint16( mab ), quint16( mca ) ) );
					out.append( Triangle( quint16( mab ), b, quint16( mbc ) ) );
					out.append( Triangle( quint16( mca ), quint16( mbc ), c ) );
					out.append( Triangle( quint16( mab ), quint16( mbc ), quint16( mca ) ) );
				} else if ( count == 2 ) {
					quint16 p = a, q = b, r = c;
					int m1 = mab, m2 = mbc;
					if ( mab >= 0 && mca >= 0 ) {
						p = c; q = a; r = b;
						m1 = mca; m2 = mab;
					} else if ( mbc >= 0 && mca >= 0 ) {
						p = b; q = c; r = a;
						m1 = mbc; m2 = mca;
					}
					out.append( Triangle( quint16( m1 ), q, quint16( m2 ) ) );
					out.append( Triangle( p, quint16( m1 ), quint16( m2 ) ) );
					out.append( Triangle( p, quint16( m2 ), r ) );
				} else {
					quint16 p = a, q = b, r = c;
					int m1 = mab;
					if ( mbc >= 0 ) {
						p = b; q = c; r = a;
						m1 = mbc;
					} else if ( mca >= 0 ) {
						p = c; q = a; r = b;
						m1 = mca;
					}
					out.append( Triangle( p, quint16( m1 ), r ) );
					out.append( Triangle( quint16( m1 ), q, r ) );
				}
			}
			model->set<int>( iS, "Num Triangles", out.size() );
			model->updateArraySize( iT );
			for ( int t = 0; t < out.size(); t++ )
				model->set<Triangle>( model->getIndex( iT, t ), out.at( t ) );
			if ( stride > 0 )
				model->set<int>( iS, "Data Size",
					( nv + int( validPokes.size() ) + int( validCuts.size() ) ) * stride
						+ out.size() * 6 );
			tlRecalcNormalsSubset( model, iS, touched );
			tlUpdateBounds( model, iS );
			model->restoreState();
			model->dataChanged( QModelIndex( iS ), QModelIndex( iS ) );
		};
		if ( model->undoStack )
			model->undoStack->push( new TlShapeStateCommand( model, iShape, tr( "Knife" ), applyKnife ) );
		else
			applyKnife();
		// the cut rebuilt the triangle list: edge/face picks on this shape
		// would silently point at the wrong elements (vertex picks survive)
		for ( int i = pickedElems.size() - 1; i >= 0; i-- )
			if ( pickedElems.at( i ).shapeBlock == sb && pickedElems.at( i ).type != 1 )
				pickedElems.remove( i );
		totalCuts += cuts.size();
		totalPokes += pokes.size();
	}
	if ( macroU )
		model->undoStack->endMacro();

	modelChanged();
	if ( totalCuts == 0 && totalPokes == 0 )
		emit gizmoStatus( tr( "Knife: the line crossed no edges" ) );
	else
		emit gizmoStatus( tr( "Knife: cut %1 edge(s), poked %2 interior point(s)" )
			.arg( totalCuts ).arg( totalPokes ) );
	update();
}

// ---------------------------------------------------------------------------
// Loop Cut (Ctrl+R)

//! Apply a loop cut: `cuts` new verts per ring edge at slide `factor` (0 = centered; ±1 slides toward the b / a
//! chain), ladder retriangulation per quad span.
static void tlApplyLoopCut( NifModel * model, const QPersistentModelIndex & pShape,
	const QVector<QPair<int, int>> & ringEdges, const QVector<QPair<int, int>> & quadTris,
	int cuts, float factor, float smooth = 0.0f, int falloff = 0,
	bool clampT = true, bool flipped = false )
{
	QModelIndex iS( pShape );
	if ( !iS.isValid() )
		return;
	QModelIndex iVD2 = model->getIndex( iS, "Vertex Data" );
	QModelIndex iT = model->getIndex( iS, "Triangles" );
	const int nv = model->get<int>( iS, "Num Vertices" );
	const int nt = model->get<int>( iS, "Num Triangles" );
	const int ds = model->get<int>( iS, "Data Size" );
	const int stride = ( nv > 0 ) ? ( ds - nt * 6 ) / nv : 0;
	cuts = std::clamp( cuts, 1, 64 );
	if ( nv + cuts * ringEdges.size() > 0xFFFF ) {
		cuts = int( ( 0xFFFF - nv ) / std::max( ringEdges.size(), qsizetype( 1 ) ) );
		// Num Vertices is a ushort: when the budget cannot fund even one cut per
		// ring edge, refuse rather than floor to 1 and wrap the count and every
		// new corner index. Same contract as tlApplyEdgeCut/extrude/bevel/rip.
		if ( cuts < 1 )
			return;
	}
	float f = std::clamp( factor, -1.0f, 1.0f );
	if ( flipped )
		f = -f;
	auto cutT = [f, cuts, clampT]( int k ) {
		float t = float( k + 1 ) / float( cuts + 1 );
		t = ( f >= 0.0f ) ? t + f * ( 1.0f - t ) : t * ( 1.0f + f );
		// Clamp keeps the loop on its edges; off allows a mild overshoot
		return clampT ? std::clamp( t, 0.001f, 0.999f )
		              : std::clamp( t, -0.5f, 1.5f );
	};
	auto readP = [&]( int v ) {
		return model->get<Vector3>( model->getIndex( iVD2, v ), "Vertex" );
	};

	model->setState( BaseModel::Processing );
	// cut verts per ring edge, ordered a -> b
	model->set<int>( iS, "Num Vertices", nv + cuts * ringEdges.size() );
	model->updateArraySize( iVD2 );
	QVector<QVector<int>> cutsOf( ringEdges.size() );
	int nvi = nv;
	for ( int i = 0; i < ringEdges.size(); i++ ) {
		cutsOf[i].resize( cuts );
		for ( int k = 0; k < cuts; k++ ) {
			tlWriteLerpVertex( model, iS, nvi, ringEdges.at( i ).first,
				ringEdges.at( i ).second, cutT( k ) );
			cutsOf[i][k] = nvi++;
		}
	}
	// ladder re-triangulation per quad
	QVector<Triangle> tv( nt );
	for ( int t = 0; t < nt; t++ )
		tv[t] = model->get<Triangle>( model->getIndex( iT, t ) );

	// smoothness: bulge the new loop along the surface normal, shaped by the
	// falloff profile across multiple cuts (Blender's Smoothness/Falloff)
	if ( smooth != 0.0f ) {
		const int n = ringEdges.size();
		const bool closedRing = ( quadTris.size() == n );
		QVector<Vector3> spanN( quadTris.size() );
		for ( int q = 0; q < quadTris.size(); q++ ) {
			const Triangle ot = tv.at( quadTris.at( q ).first );
			Vector3 nn = Vector3::crossproduct( readP( ot[1] ) - readP( ot[0] ),
				readP( ot[2] ) - readP( ot[0] ) );
			nn.normalize();
			spanN[q] = nn;
		}
		for ( int i = 0; i < n; i++ ) {
			int qa = i - 1, qb = i;
			if ( qa < 0 )
				qa = closedRing ? quadTris.size() - 1 : -1;
			if ( qb >= quadTris.size() )
				qb = -1;
			Vector3 nn;
			if ( qa >= 0 )
				nn += spanN.at( qa );
			if ( qb >= 0 )
				nn += spanN.at( qb );
			nn.normalize();
			const float len = ( readP( ringEdges.at( i ).second )
				- readP( ringEdges.at( i ).first ) ).length();
			for ( int k = 0; k < cuts; k++ ) {
				const float t = float( k + 1 ) / float( cuts + 1 );
				const float u = 1.0f - std::fabs( 2.0f * t - 1.0f );
				float w;
				switch ( falloff ) {
				case 1:  w = u * u; break;						// Sharp
				case 2:  w = u; break;							// Linear
				case 3:  w = std::sin( u * 1.5707963f ); break;	// Sphere
				case 4:  w = u * u * ( 3.0f - 2.0f * u ); break;	// Smooth
				default: w = u * ( 2.0f - u ); break;			// Inverse Square
				}
				if ( cuts == 1 )
					w = 1.0f;
				const int v = cutsOf.at( i ).at( k );
				tlSetVertexLocal( model, iS, v, readP( v ) + nn * ( smooth * len * w ) );
			}
		}
	}

	QVector<Triangle> extra;
	QSet<int> touched;
	for ( int q = 0; q < quadTris.size(); q++ ) {
		const int i = q;
		const int j = ( q + 1 ) % ringEdges.size();
		// rows of the ladder: a-chain, the cut rungs, then the b-chain
		QVector<QPair<int, int>> rows;
		rows.append( { ringEdges.at( i ).first, ringEdges.at( j ).first } );
		for ( int k = 0; k < cuts; k++ )
			rows.append( { cutsOf.at( i ).at( k ), cutsOf.at( j ).at( k ) } );
		rows.append( { ringEdges.at( i ).second, ringEdges.at( j ).second } );
		// reference winding from the quad's first original triangle
		const Triangle ot = tv.at( quadTris.at( q ).first );
		Vector3 refN = Vector3::crossproduct( readP( ot[1] ) - readP( ot[0] ),
			readP( ot[2] ) - readP( ot[0] ) );
		QVector<Triangle> cell;
		for ( int k = 0; k + 1 < rows.size(); k++ ) {
			const quint16 u0 = quint16( rows.at( k ).first );
			const quint16 v0 = quint16( rows.at( k ).second );
			const quint16 u1 = quint16( rows.at( k + 1 ).first );
			const quint16 v1 = quint16( rows.at( k + 1 ).second );
			cell.append( Triangle( u0, v0, v1 ) );
			cell.append( Triangle( u0, v1, u1 ) );
		}
		for ( Triangle & t : cell ) {
			Vector3 n = Vector3::crossproduct( readP( t[1] ) - readP( t[0] ),
				readP( t[2] ) - readP( t[0] ) );
			if ( Vector3::dotproduct( n, refN ) < 0.0f )
				std::swap( t[1], t[2] );
			touched << t[0] << t[1] << t[2];
		}
		// first two cells replace the quad's original triangles in place
		tv[quadTris.at( q ).first] = cell.at( 0 );
		tv[quadTris.at( q ).second] = cell.at( 1 );
		for ( int k = 2; k < cell.size(); k++ )
			extra.append( cell.at( k ) );
	}
	model->set<int>( iS, "Num Triangles", nt + extra.size() );
	model->updateArraySize( iT );
	for ( int t = 0; t < nt; t++ )
		model->set<Triangle>( model->getIndex( iT, t ), tv.at( t ) );
	for ( int t = 0; t < extra.size(); t++ )
		model->set<Triangle>( model->getIndex( iT, nt + t ), extra.at( t ) );
	if ( stride > 0 )
		model->set<int>( iS, "Data Size",
			( nv + cuts * int( ringEdges.size() ) ) * stride + ( nt + extra.size() ) * 6 );
	tlRecalcNormalsSubset( model, iS, touched );
	model->restoreState();
	model->dataChanged( QModelIndex( iS ), QModelIndex( iS ) );
}

//! Blender's loop cut over plain triangles degenerates to a single edge:
//! split the hovered edge with `cuts` verts and fan the (<=2) adjacent tris.
static void tlApplyEdgeCut( NifModel * model, const QPersistentModelIndex & pShape,
	int va, int vb, int cuts, float factor, bool clampT = true, bool flipped = false )
{
	QModelIndex iS( pShape );
	if ( !iS.isValid() )
		return;
	QModelIndex iVD = model->getIndex( iS, "Vertex Data" );
	QModelIndex iT = model->getIndex( iS, "Triangles" );
	const int nv = model->get<int>( iS, "Num Vertices" );
	const int nt = model->get<int>( iS, "Num Triangles" );
	const int ds = model->get<int>( iS, "Data Size" );
	const int stride = ( nv > 0 ) ? ( ds - nt * 6 ) / nv : 0;
	cuts = std::clamp( cuts, 1, 64 );
	if ( nv + cuts > 0xFFFF )
		return;
	float f = std::clamp( factor, -1.0f, 1.0f );
	if ( flipped )
		f = -f;
	auto cutT = [f, cuts, clampT]( int k ) {
		float t = float( k + 1 ) / float( cuts + 1 );
		t = ( f >= 0.0f ) ? t + f * ( 1.0f - t ) : t * ( 1.0f + f );
		return clampT ? std::clamp( t, 0.001f, 0.999f ) : std::clamp( t, -0.5f, 1.5f );
	};
	model->setState( BaseModel::Processing );
	model->set<int>( iS, "Num Vertices", nv + cuts );
	model->updateArraySize( iVD );
	QVector<int> mids( cuts );
	for ( int k = 0; k < cuts; k++ ) {
		tlWriteLerpVertex( model, iS, nv + k, va, vb, cutT( k ) );
		mids[k] = nv + k;
	}
	QVector<Triangle> tv( nt );
	for ( int t = 0; t < nt; t++ )
		tv[t] = model->get<Triangle>( model->getIndex( iT, t ) );
	QVector<Triangle> extra;
	QSet<int> touched;
	touched << va << vb;
	for ( int m : std::as_const( mids ) )
		touched << m;
	for ( int t = 0; t < nt; t++ ) {
		const Triangle & tr = tv.at( t );
		if ( tr[0] == tr[1] || tr[1] == tr[2] || tr[0] == tr[2] )
			continue;
		int e = -1;
		bool fwd = true;
		for ( int i = 0; i < 3; i++ ) {
			const int a = tr[i], b = tr[( i + 1 ) % 3];
			if ( a == va && b == vb ) { e = i; fwd = true; break; }
			if ( a == vb && b == va ) { e = i; fwd = false; break; }
		}
		if ( e < 0 )
			continue;
		const int c = tr[( e + 2 ) % 3];
		touched << c;
		// fan a -> mids -> b against apex c, preserving the winding
		QVector<int> chain;
		chain << ( fwd ? va : vb );
		if ( fwd ) {
			for ( int m : std::as_const( mids ) )
				chain << m;
		} else {
			for ( int k = cuts - 1; k >= 0; k-- )
				chain << mids.at( k );
		}
		chain << ( fwd ? vb : va );
		tv[t] = Triangle( quint16( chain.at( 0 ) ), quint16( chain.at( 1 ) ), quint16( c ) );
		for ( int k = 1; k + 1 < chain.size(); k++ )
			extra.append( Triangle( quint16( chain.at( k ) ), quint16( chain.at( k + 1 ) ), quint16( c ) ) );
	}
	model->set<int>( iS, "Num Triangles", nt + extra.size() );
	model->updateArraySize( iT );
	for ( int t = 0; t < nt; t++ )
		model->set<Triangle>( model->getIndex( iT, t ), tv.at( t ) );
	for ( int t = 0; t < extra.size(); t++ )
		model->set<Triangle>( model->getIndex( iT, nt + t ), extra.at( t ) );
	if ( stride > 0 )
		model->set<int>( iS, "Data Size", ( nv + cuts ) * stride + ( nt + extra.size() ) * 6 );
	tlRecalcNormalsSubset( model, iS, touched );
	model->restoreState();
	model->dataChanged( QModelIndex( iS ), QModelIndex( iS ) );
}

void GLView::loopCut()
{
	// Ctrl+R is modal now (Blender): this entry just arms it
	beginLoopCut();
}

void GLView::beginLoopCut()
{
	if ( !model || !editMode ) {
		emit gizmoStatus( tr( "Loop Cut needs edit mode" ) );
		return;
	}
	if ( gizmoMode != 0 || riggingWeightPaintMode || vertexPaintMode || segmentPaintMode )
		return;
	if ( loopCutActive )
		return;
	if ( knifeActive )
		cancelKnife();
	boxSelecting = false;
	boxSelectDrag = false;
	circleSelecting = false;
	circlePainting = false;
	circleErasing = false;
	loopCutActive = true;
	loopCutCuts = 1;
	loopCutTyped = -1;
	loopCutShape = -1;
	loopCutSeedEdge = 0;
	loopCutRingEdges.clear();
	loopCutQuadTris.clear();
	loopCutSeedSel = pickedElems;
	setCursor( Qt::CrossCursor );
	loopCutProbe( QPointF( mapFromGlobal( QCursor::pos() ) ) );
	emit gizmoStatus( tr( "Loop Cut: hover a quad-strip edge — wheel/digits set cuts, LMB confirms, RMB/Esc cancels" ) );
	update();
}

void GLView::cancelLoopCut()
{
	loopCutActive = false;
	loopCutShape = -1;
	loopCutSeedEdge = 0;
	loopCutRingEdges.clear();
	loopCutQuadTris.clear();
	loopCutAdjShape = -1;
	loopCutTriCache.clear();
	loopCutAdjCache.clear();
	unsetCursor();
	update();
}

void GLView::loopCutProbe( const QPointF & pos )
{
	if ( !model || !loopCutActive )
		return;
	// the edge under the cursor seeds the ring (same trick as edge-loop select)
	const int savedPickMode = pickMode;
	pickMode = 2;
	PickedElement pe;
	const bool picked = pickElementUnder( pos, pe );
	pickMode = savedPickMode;
	if ( !picked || pe.type != 2 || pe.shapeBlock < 0 )
		return;		// off-mesh: keep the last valid preview (Blender)
	auto ekey = []( int a, int b ) {
		if ( a > b ) std::swap( a, b );
		return ( quint64( quint32( a ) ) << 32 ) | quint32( b );
	};
	const quint64 seedKey = ekey( pe.e0, pe.e1 );
	if ( pe.shapeBlock == loopCutShape && seedKey == loopCutSeedEdge )
		return;
	const int sb = pe.shapeBlock;
	QModelIndex iShape = model->getBlockIndex( sb );
	if ( !model->blockInherits( iShape, "BSTriShape" ) )
		return;

	// per-shape triangle + adjacency cache: a probe runs per mouse move and
	// must not rebuild an O(T) hash on a big mesh every time
	if ( loopCutAdjShape != sb ) {
		loopCutTriCache.clear();
		loopCutAdjCache.clear();
		QModelIndex iTris = model->getIndex( iShape, "Triangles" );
		const int numTris = model->get<int>( iShape, "Num Triangles" );
		loopCutTriCache.resize( numTris );
		for ( int t = 0; t < numTris; t++ )
			loopCutTriCache[t] = model->get<Triangle>( model->getIndex( iTris, t ) );
		for ( int t = 0; t < numTris; t++ ) {
			const Triangle & tt = loopCutTriCache.at( t );
			if ( tt[0] == tt[1] || tt[1] == tt[2] || tt[0] == tt[2] )
				continue;
			for ( int e = 0; e < 3; e++ )
				loopCutAdjCache[ekey( tt[e], tt[( e + 1 ) % 3] )] << t;
		}
		loopCutAdjShape = sb;
	}
	const QVector<Triangle> & tris = loopCutTriCache;
	const QHash<quint64, QVector<int>> & edgeTris = loopCutAdjCache;
	QModelIndex iVD = model->getIndex( iShape, "Vertex Data" );
	auto readPos = [&]( int v ) {
		return model->get<Vector3>( model->getIndex( iVD, v ), "Vertex" );
	};
	auto thirdVert = [&]( int t, int a, int b ) {
		for ( int c = 0; c < 3; c++ )
			if ( tris[t][c] != a && tris[t][c] != b )
				return int( tris[t][c] );
		return -1;
	};

	// ring walk: from oriented edge (a,b) + the walk-side triangle, hop the tri-pair "quad" to the parallel
	// edge; orientation keeps a on the a-chain.
	struct RingStep { int a2 = -1, b2 = -1, triA = -1, triB = -1; };
	auto step = [&]( int a, int b, int triA ) -> RingStep {
		RingStep r;
		if ( triA < 0 )
			return r;
		const int c = thirdVert( triA, a, b );
		if ( c < 0 )
			return r;
		const Vector3 eDir = ( readPos( b ) - readPos( a ) );
		float bestDot = -1.0f;
		for ( int x : { a, b } ) {
			const QVector<int> adj = edgeTris.value( ekey( x, c ) );
			int triB = -1;
			for ( int t : adj )
				if ( t != triA )
					triB = t;
			if ( triB < 0 )
				continue;
			const int y = thirdVert( triB, x, c );
			if ( y < 0 || y == a || y == b )
				continue;
			// Blender: a loop cut runs through QUADS only — plain triangles stop the loop.
			if ( !isQuadDiagonal( sb, x, c ) )
				continue;
			Vector3 f = readPos( y ) - readPos( c );
			const float d = std::fabs( Vector3::dotproduct( f, eDir ) )
				/ std::max( f.length() * eDir.length(), 1.0e-9f );
			if ( d > bestDot ) {
				bestDot = d;
				r.triA = triA;
				r.triB = triB;
				if ( x == b ) {		// diag leaves b: c sits on the a-chain
					r.a2 = c;
					r.b2 = y;
				} else {			// diag leaves a: c sits on the b-chain
					r.a2 = y;
					r.b2 = c;
				}
			}
		}
		return r;
	};

	struct RingEdge { int a, b; };
	QVector<RingEdge> ring;
	QVector<QPair<int, int>> quads;	// (triA, triB) between ring[i] and ring[i+1]
	bool closed = false;
	{
		const int a0 = pe.e0, b0 = pe.e1;
		const QVector<int> seedTris = edgeTris.value( ekey( a0, b0 ) );
		QSet<int> usedTris;
		// direction 1
		QVector<RingEdge> fwd;
		QVector<QPair<int, int>> fq;
		int a = a0, b = b0;
		int walkTri = seedTris.value( 0, -1 );
		fwd.append( { a, b } );
		while ( true ) {
			RingStep r = step( a, b, walkTri );
			if ( r.a2 < 0 || usedTris.contains( r.triA ) || usedTris.contains( r.triB ) )
				break;
			usedTris << r.triA << r.triB;
			fq.append( { r.triA, r.triB } );
			if ( ( r.a2 == a0 && r.b2 == b0 ) || ( r.a2 == b0 && r.b2 == a0 ) ) {
				closed = true;
				break;
			}
			fwd.append( { r.a2, r.b2 } );
			a = r.a2;
			b = r.b2;
			const QVector<int> adj = edgeTris.value( ekey( a, b ) );
			walkTri = -1;
			for ( int t : adj )
				if ( !usedTris.contains( t ) )
					walkTri = t;
			if ( walkTri < 0 )
				break;
		}
		ring = fwd;
		quads = fq;
		if ( !closed && seedTris.size() > 1 ) {
			// direction 2: walk the other side, then splice reversed in front
			QVector<RingEdge> bwd;
			QVector<QPair<int, int>> bq;
			a = a0;
			b = b0;
			walkTri = seedTris.value( 1, -1 );
			while ( true ) {
				RingStep r = step( a, b, walkTri );
				if ( r.a2 < 0 || usedTris.contains( r.triA ) || usedTris.contains( r.triB ) )
					break;
				usedTris << r.triA << r.triB;
				bq.append( { r.triA, r.triB } );
				bwd.append( { r.a2, r.b2 } );
				a = r.a2;
				b = r.b2;
				const QVector<int> adj = edgeTris.value( ekey( a, b ) );
				walkTri = -1;
				for ( int t : adj )
					if ( !usedTris.contains( t ) )
						walkTri = t;
				if ( walkTri < 0 )
					break;
			}
			// prepend the backward walk (reversed order, same chain sides)
			QVector<RingEdge> all;
			QVector<QPair<int, int>> allQ;
			for ( int i = bwd.size() - 1; i >= 0; i-- )
				all.append( bwd.at( i ) );
			all += ring;
			for ( int i = bq.size() - 1; i >= 0; i-- )
				allQ.append( bq.at( i ) );
			allQ += quads;
			ring = all;
			quads = allQ;
		}
	}
	if ( quads.isEmpty() ) {
		// no quad ring from here (plain triangles, boundary, pole): Blender
		// degenerates to a single-vertex cut on the hovered edge — the
		// preview becomes a dot and confirming splits just this edge
		loopCutShape = sb;
		loopCutSeedEdge = seedKey;
		loopCutRingEdges = { { pe.e0, pe.e1 } };
		loopCutQuadTris.clear();
		loopCutClosed = false;
		update();
		return;
	}

	loopCutShape = sb;
	loopCutSeedEdge = seedKey;
	loopCutRingEdges.clear();
	for ( const RingEdge & e : std::as_const( ring ) )
		loopCutRingEdges.append( { e.a, e.b } );
	loopCutQuadTris = quads;
	loopCutClosed = closed;
	update();
}

void GLView::loopCutConfirmRing()
{
	if ( !loopCutActive )
		return;
	if ( loopCutShape < 0 || loopCutRingEdges.isEmpty() ) {
		emit gizmoStatus( tr( "Loop Cut: hover an edge of the edited mesh first" ) );
		return;
	}
	QModelIndex iShape = model->getBlockIndex( loopCutShape );
	if ( !iShape.isValid() || !model->undoStack ) {
		cancelLoopCut();
		return;
	}
	const int nvBase = model->get<int>( iShape, "Num Vertices" );

	// plain-triangle fallback: the "loop" is a single edge — split it
	if ( loopCutQuadTris.isEmpty() ) {
		const int va = loopCutRingEdges.first().first;
		const int vb = loopCutRingEdges.first().second;
		const int ecuts = std::clamp( loopCutCuts, 1,
			std::max( 1, 0xFFFF - nvBase ) );
		NifModel * mdl = model;
		const QPersistentModelIndex pShape( iShape );
		const int sb = loopCutShape;
		model->undoStack->push( new TlShapeStateCommand( model, iShape, tr( "Edge Cut" ),
			[mdl, pShape, va, vb, ecuts]() {
				tlApplyEdgeCut( mdl, pShape, va, vb, ecuts, 0.0f );
			} ) );
		modelChanged();
		pickedElems.clear();
		for ( int k = 0; k < ecuts; k++ ) {
			PickedElement npe;
			npe.shapeBlock = sb;
			npe.type = 1;
			npe.e0 = nvBase + k;
			pickedElems.append( npe );
		}
		pickMode = 1;
		refreshPickedElementPositions();
		const QVector<PickedElement> eseed = loopCutSeedSel;
		lastOpExRerun = [this, mdl, pShape, va, vb]( const QVector<TlOpParam> & ps ) {
			QModelIndex iS( pShape );
			if ( !iS.isValid() )
				return;
			const int rcuts = std::clamp( int( ps.value( 0 ).value + 0.5 ), 1, 64 );
			const float rfac = std::clamp( float( ps.value( 1 ).value ), -1.0f, 1.0f );
			const bool rclamp = ps.value( 2 ).value >= 0.5;
			const bool rflip = ps.value( 3 ).value >= 0.5;
			mdl->undoStack->push( new TlShapeStateCommand( mdl, iS, tr( "Edge Cut" ),
				[mdl, pShape, va, vb, rcuts, rfac, rclamp, rflip]() {
					tlApplyEdgeCut( mdl, pShape, va, vb, rcuts, rfac, rclamp, rflip );
				} ) );
			modelChanged();
		};
		QVector<TlOpParam> eps( 4 );
		eps[0].label = tr( "Number of Cuts" );
		eps[0].type = TlOpParam::Int;
		eps[0].value = ecuts;
		eps[0].mn = 1.0;
		eps[0].mx = 64.0;
		eps[0].step = 1.0;
		eps[1].label = tr( "Factor" );
		eps[1].type = TlOpParam::Float;
		eps[1].value = 0.0;
		eps[1].mn = -1.0;
		eps[1].mx = 1.0;
		eps[1].step = 0.02;
		eps[1].decimals = 2;
		eps[2].label = tr( "Clamp" );
		eps[2].type = TlOpParam::Bool;
		eps[2].value = 1.0;
		eps[3].label = tr( "Flipped" );
		eps[3].type = TlOpParam::Bool;
		eps[3].value = 0.0;
		armOperatorPanelEx( tr( "Edge Cut" ), eps, 1, eseed );
		loopCutActive = false;
		loopCutShape = -1;
		loopCutAdjShape = -1;
		loopCutTriCache.clear();
		loopCutAdjCache.clear();
		unsetCursor();
		emit gizmoStatus( tr( "Edge Cut: %1 vertex(es) placed centered on the edge (plain triangles here — quads make a full loop)" ).arg( ecuts ) );
		update();
		return;
	}
	// effective cut count under the 65,535-vert cap (same clamp as the
	// apply, so the deterministic new-vert indices stay in sync)
	int cuts = std::clamp( loopCutCuts, 1, 64 );
	if ( nvBase + cuts * loopCutRingEdges.size() > 0xFFFF ) {
		cuts = int( ( 0xFFFF - nvBase )
			/ std::max( loopCutRingEdges.size(), qsizetype( 1 ) ) );
		if ( cuts < 1 ) {
			// one cut per ring edge already overruns the ushort Num Vertices;
			// cancel instead of wrapping the count and the new corner indices
			loopCutActive = false;
			loopCutShape = -1;
			loopCutAdjShape = -1;
			loopCutTriCache.clear();
			loopCutAdjCache.clear();
			unsetCursor();
			emit gizmoStatus( tr( "Loop Cut cancelled: a %1-edge loop would exceed the 65,535-vertex limit (%2 in use)" )
				.arg( loopCutRingEdges.size() ).arg( nvBase ) );
			update();
			return;
		}
	}

	NifModel * mdl = model;
	const QPersistentModelIndex pShape( iShape );
	const QVector<QPair<int, int>> ringEdges = loopCutRingEdges;
	const QVector<QPair<int, int>> quadTris = loopCutQuadTris;
	const int sb = loopCutShape;
	const QSet<quint64> oldMarks = quadMarksFor( sb );

	// cell diagonals of the new ladder, derived the same way tlApplyLoopCut builds its rows: per span q the
	// rows are (aI,aJ), the cut rungs, then (bI,bJ); each row pair forms one cell whose hidden diagonal is
	// (row[k].first, row[k+1].second).
	auto cellDiagonals = [ringEdges, quadTris]( int nCuts, int nv0 ) {
		QSet<quint64> dg;
		const int n = ringEdges.size();
		for ( int q = 0; q < quadTris.size(); q++ ) {
			const int i = q, j = ( q + 1 ) % n;
			QVector<QPair<int, int>> rows;
			rows.append( { ringEdges.at( i ).first, ringEdges.at( j ).first } );
			for ( int k = 0; k < nCuts; k++ )
				rows.append( { nv0 + i * nCuts + k, nv0 + j * nCuts + k } );
			rows.append( { ringEdges.at( i ).second, ringEdges.at( j ).second } );
			for ( int k = 0; k + 1 < rows.size(); k++ )
				dg.insert( quadEdgeKey( rows.at( k ).first, rows.at( k + 1 ).second ) );
		}
		return dg;
	};

	// the whole gesture (cut + quad marks) is ONE undo step; the cut is
	// placed CENTERED (Blender: slide afterwards via the panel's Factor)
	model->undoStack->beginMacro( tr( "Loop Cut" ) );
	model->undoStack->push( new TlShapeStateCommand( model, iShape, tr( "Loop Cut" ),
		[mdl, pShape, ringEdges, quadTris, cuts]() {
			tlApplyLoopCut( mdl, pShape, ringEdges, quadTris, cuts, 0.0f );
		} ) );
	// the new cells stay QUADS: every cell diagonal gets a quad mark
	setQuadMarks( sb, oldMarks + cellDiagonals( cuts, nvBase ), tr( "Loop Cut" ),
		nvBase + cuts * int( ringEdges.size() ) );
	model->undoStack->endMacro();
	modelChanged();

	// the new loop lands selected as EDGES (orange), Blender-style
	pickedElems.clear();
	const int nRing = ringEdges.size();
	for ( int k = 0; k < cuts; k++ ) {
		for ( int q = 0; q < quadTris.size(); q++ ) {
			const int i = q, j = ( q + 1 ) % nRing;
			PickedElement pe;
			pe.shapeBlock = sb;
			pe.type = 2;
			pe.e0 = nvBase + i * cuts + k;
			pe.e1 = nvBase + j * cuts + k;
			pickedElems.append( pe );
		}
	}
	pickMode = 2;
	refreshPickedElementPositions();

	// adjust panel: Number of Cuts + Factor, re-run as one macro
	const QVector<PickedElement> seed = loopCutSeedSel;
	lastOpExRerun = [this, mdl, pShape, ringEdges, quadTris, sb, oldMarks, cellDiagonals](
		const QVector<TlOpParam> & ps ) {
		QModelIndex iS( pShape );
		if ( !iS.isValid() )
			return;
		const int rcuts = std::clamp( int( ps.value( 0 ).value + 0.5 ), 1, 64 );
		const float rsmooth = std::clamp( float( ps.value( 1 ).value ), -4.0f, 4.0f );
		const int rfall = std::clamp( int( ps.value( 2 ).value + 0.5 ), 0, 4 );
		const float rfac = std::clamp( float( ps.value( 3 ).value ), -1.0f, 1.0f );
		const bool rflip = ps.value( 4 ).value >= 0.5;
		const bool rclamp = ps.value( 5 ).value >= 0.5;
		const int nv0 = mdl->get<int>( iS, "Num Vertices" );
		mdl->undoStack->beginMacro( tr( "Loop Cut" ) );
		mdl->undoStack->push( new TlShapeStateCommand( mdl, iS, tr( "Loop Cut" ),
			[mdl, pShape, ringEdges, quadTris, rcuts, rfac, rsmooth, rfall, rclamp, rflip]() {
				tlApplyLoopCut( mdl, pShape, ringEdges, quadTris, rcuts, rfac,
					rsmooth, rfall, rclamp, rflip );
			} ) );
		setQuadMarks( sb, oldMarks + cellDiagonals( rcuts, nv0 ), tr( "Loop Cut" ),
			nv0 + rcuts * int( ringEdges.size() ) );
		mdl->undoStack->endMacro();
		modelChanged();
	};
	QVector<TlOpParam> ps( 6 );
	ps[0].label = tr( "Number of Cuts" );
	ps[0].type = TlOpParam::Int;
	ps[0].value = cuts;
	ps[0].mn = 1.0;
	ps[0].mx = 64.0;
	ps[0].step = 1.0;
	ps[1].label = tr( "Smoothness" );
	ps[1].type = TlOpParam::Float;
	ps[1].value = 0.0;
	ps[1].mn = -4.0;
	ps[1].mx = 4.0;
	ps[1].step = 0.02;
	ps[1].decimals = 2;
	ps[2].label = tr( "Falloff" );
	ps[2].type = TlOpParam::Enum;
	ps[2].value = 0.0;
	ps[2].enumNames = { tr( "Inverse Square" ), tr( "Sharp" ), tr( "Linear" ),
		tr( "Sphere" ), tr( "Smooth" ) };
	ps[3].label = tr( "Factor" );
	ps[3].type = TlOpParam::Float;
	ps[3].value = 0.0;
	ps[3].mn = -1.0;
	ps[3].mx = 1.0;
	ps[3].step = 0.02;
	ps[3].decimals = 2;
	ps[4].label = tr( "Flipped" );
	ps[4].type = TlOpParam::Bool;
	ps[4].value = 0.0;
	ps[5].label = tr( "Clamp" );
	ps[5].type = TlOpParam::Bool;
	ps[5].value = 1.0;
	armOperatorPanelEx( tr( "Loop Cut" ), ps, 1, seed );

	const int nLoop = nRing * cuts;
	loopCutActive = false;
	loopCutShape = -1;
	loopCutAdjShape = -1;
	loopCutTriCache.clear();
	loopCutAdjCache.clear();
	unsetCursor();
	emit gizmoStatus( tr( "Loop Cut: %1-vert loop placed centered — Cuts / Factor in the panel" )
		.arg( nLoop ) );
	update();
}

bool GLView::loopCutModalKey( int key )
{
	if ( !loopCutActive )
		return false;
	int c = loopCutCuts;
	if ( key >= Qt::Key_0 && key <= Qt::Key_9 ) {
		const int d = key - Qt::Key_0;
		loopCutTyped = ( loopCutTyped < 0 ) ? d : loopCutTyped * 10 + d;
		loopCutTyped = std::min( loopCutTyped, 64 );
		c = std::max( loopCutTyped, 1 );
	} else if ( key == Qt::Key_Backspace ) {
		loopCutTyped = ( loopCutTyped >= 10 ) ? loopCutTyped / 10 : -1;
		c = ( loopCutTyped > 0 ) ? loopCutTyped : 1;
	} else if ( key == Qt::Key_Plus || key == Qt::Key_Equal ) {
		loopCutTyped = -1;
		c = c + 1;
	} else if ( key == Qt::Key_Minus ) {
		loopCutTyped = -1;
		c = c - 1;
	} else {
		return false;
	}
	loopCutCuts = std::clamp( c, 1, 64 );
	emit gizmoStatus( tr( "Loop Cut: %1 cut(s) — digits type a count, +/- adjust, LMB/Enter confirms" )
		.arg( loopCutCuts ) );
	update();
	return true;
}

// ---------------------------------------------------------------------------
// Dissolve Vertices (Ctrl+X) / Symmetrize

void GLView::dissolveVerts()
{
	int sb = -1;
	QSet<int> sv;
	if ( !vertexOpTarget( sb, sv, "Dissolve" ) )
		return;
	QModelIndex iShape = model->getBlockIndex( sb );
	const QPersistentModelIndex pShape( iShape );
	const QVector<int> victims( sv.constBegin(), sv.constEnd() );

	auto applyDissolve = [this, pShape, victims]() {
		QModelIndex iS( pShape );
		if ( !iS.isValid() )
			return;
		QModelIndex iVD = model->getIndex( iS, "Vertex Data" );
		QModelIndex iT = model->getIndex( iS, "Triangles" );
		const int nv = model->get<int>( iS, "Num Vertices" );
		const int nt = model->get<int>( iS, "Num Triangles" );
		const int ds = model->get<int>( iS, "Data Size" );
		const int stride = ( nv > 0 ) ? ( ds - nt * 6 ) / nv : 0;
		QVector<Triangle> tv( nt );
		for ( int t = 0; t < nt; t++ )
			tv[t] = model->get<Triangle>( model->getIndex( iT, t ) );
		QVector<Vector3> pos( nv );
		for ( int i = 0; i < nv; i++ )
			pos[i] = model->get<Vector3>( model->getIndex( iVD, i ), "Vertex" );

		QSet<int> removed;
		int skipped = 0;
		for ( int v : victims ) {
			if ( v < 0 || v >= nv || removed.contains( v ) )
				continue;
			// the vert's 1-ring: incident tris and the boundary loop around it
			QVector<int> incident;
			QHash<int, int> next;	// directed rim edges (tri winding order)
			bool bad = false;
			for ( int t = 0; t < tv.size() && !bad; t++ ) {
				const Triangle & tr = tv.at( t );
				if ( tr[0] != v && tr[1] != v && tr[2] != v )
					continue;
				if ( tr[0] == tr[1] || tr[1] == tr[2] || tr[0] == tr[2] ) {
					incident.append( t );	// scaffold: drop with the vert
					continue;
				}
				incident.append( t );
				for ( int e = 0; e < 3; e++ ) {
					const int a = tr[e], b = tr[( e + 1 ) % 3];
					if ( a == v || b == v )
						continue;
					if ( next.contains( a ) ) {
						bad = true;	// non-manifold fan
						break;
					}
					next.insert( a, b );
				}
			}
			if ( bad || next.isEmpty() ) {
				skipped++;
				continue;
			}
			// chain the rim into ONE closed loop (interior verts only, v1)
			QVector<int> loop;
			const int start = next.constBegin().key();
			int cur = start;
			bool closedLoop = false;
			for ( int guard = 0; guard <= next.size(); guard++ ) {
				loop.append( cur );
				auto it = next.constFind( cur );
				if ( it == next.constEnd() )
					break;
				cur = it.value();
				if ( cur == start ) {
					closedLoop = true;
					break;
				}
			}
			if ( !closedLoop || loop.size() != next.size() || loop.size() < 3 ) {
				skipped++;	// boundary vert or split fan: leave it
				continue;
			}
			// remove the incident tris, cap the loop (tri-winding rim order =
			// cap order: the shared-edge rule keeps the cap facing outward)
			std::sort( incident.begin(), incident.end(), std::greater<int>() );
			for ( int t : std::as_const( incident ) )
				tv.removeAt( t );
			QVector<Vector3> lpos( loop.size() );
			for ( int i = 0; i < loop.size(); i++ )
				lpos[i] = pos.at( loop.at( i ) );
			const QVector<Triangle> cap = tlEarClip( lpos );
			for ( const Triangle & c : cap )
				tv.append( Triangle( quint16( loop.at( c[0] ) ), quint16( loop.at( c[1] ) ),
					quint16( loop.at( c[2] ) ) ) );
			removed << v;
		}
		if ( removed.isEmpty() ) {
			emit gizmoStatus( tr( "Dissolve: nothing dissolvable (boundary or non-manifold verts)" ) );
			return;
		}

		model->setState( BaseModel::Processing );
		// compact the removed verts (forward row copy) and remap the triangles
		QVector<int> remap( nv, -1 );
		int j = 0;
		for ( int i = 0; i < nv; i++ ) {
			if ( removed.contains( i ) )
				continue;
			if ( j != i )
				tlCopyItemValues( model, model->getIndex( iVD, i ), model->getIndex( iVD, j ) );
			remap[i] = j++;
		}
		QVector<Triangle> kept;
		kept.reserve( tv.size() );
		for ( const Triangle & tr : std::as_const( tv ) ) {
			const int a = remap[tr[0]], b = remap[tr[1]], c = remap[tr[2]];
			if ( a < 0 || b < 0 || c < 0 )
				continue;
			kept.append( Triangle( quint16( a ), quint16( b ), quint16( c ) ) );
		}
		model->set<int>( iS, "Num Vertices", j );
		model->updateArraySize( iVD );
		model->set<int>( iS, "Num Triangles", kept.size() );
		model->updateArraySize( iT );
		for ( int t = 0; t < kept.size(); t++ )
			model->set<Triangle>( model->getIndex( iT, t ), kept.at( t ) );
		if ( stride > 0 )
			model->set<int>( iS, "Data Size", j * stride + kept.size() * 6 );
		// the rim set is hard to track through the remap: recompute the whole
		// shape's normals (cheap enough, and always correct)
		QSet<int> all;
		for ( int i = 0; i < j; i++ )
			all << i;
		tlRecalcNormalsSubset( model, iS, all );
		tlUpdateBounds( model, iS );
		model->restoreState();
		model->dataChanged( QModelIndex( iS ), QModelIndex( iS ) );
		emit gizmoStatus( tr( "Dissolved %1 vert(s)%2" ).arg( removed.size() )
			.arg( victims.size() - removed.size() > 0
				? tr( " (%1 skipped: boundary/non-manifold)" ).arg( victims.size() - removed.size() )
				: QString() ) );
	};
	if ( model->undoStack )
		model->undoStack->push( new TlShapeStateCommand( model, iShape, tr( "Dissolve" ), applyDissolve ) );
	else
		applyDissolve();
	pickedElems.clear();
	modelChanged();
}

void GLView::symmetrizeShape()
{
	// operates on the whole active edited mesh (Blender's Symmetrize)
	if ( !model || !editMode || editShapeBlock < 0 ) {
		emit gizmoStatus( tr( "Symmetrize needs edit mode" ) );
		return;
	}
	const int sb = editShapeBlock;
	QModelIndex iShape = model->getBlockIndex( sb );
	if ( !model->blockInherits( iShape, "BSTriShape" ) ) {
		emit gizmoStatus( tr( "Symmetrize is supported on FO4 (BSTriShape) meshes only" ) );
		return;
	}
	const QPersistentModelIndex pShape( iShape );

	// axis: 0..5 = +X→−X, −X→+X, +Y→−Y, −Y→+Y, +Z→−Z, −Z→+Z
	auto applySymmetrize = [this, pShape]( int axisMode, float mergeDist ) {
		QModelIndex iS( pShape );
		if ( !iS.isValid() )
			return;
		const int axis = axisMode / 2;
		const float keepSign = ( axisMode % 2 == 0 ) ? 1.0f : -1.0f;
		mergeDist = std::max( mergeDist, 1.0e-6f );
		QModelIndex iVD = model->getIndex( iS, "Vertex Data" );
		QModelIndex iT = model->getIndex( iS, "Triangles" );
		const int nv = model->get<int>( iS, "Num Vertices" );
		const int nt = model->get<int>( iS, "Num Triangles" );
		const int ds = model->get<int>( iS, "Data Size" );
		const int stride = ( nv > 0 ) ? ( ds - nt * 6 ) / nv : 0;
		QVector<Vector3> pos( nv );
		for ( int i = 0; i < nv; i++ )
			pos[i] = model->get<Vector3>( model->getIndex( iVD, i ), "Vertex" );
		QVector<Triangle> tv( nt );
		for ( int t = 0; t < nt; t++ )
			tv[t] = model->get<Triangle>( model->getIndex( iT, t ) );

		// classes: keep (kept side), plane (welds), discard (mirrored side)
		enum { Keep, Plane, Discard };
		QVector<int> cls( nv );
		int keepCount = 0;
		for ( int i = 0; i < nv; i++ ) {
			const float c = pos.at( i )[axis] * keepSign;
			cls[i] = ( c > mergeDist ) ? Keep : ( c >= -mergeDist ? Plane : Discard );
			if ( cls.at( i ) != Discard )
				keepCount++;
		}
		int mirrorCount = 0;
		for ( int i = 0; i < nv; i++ )
			if ( cls.at( i ) == Keep )
				mirrorCount++;
		if ( keepCount + mirrorCount > 0xFFFF ) {
			emit gizmoStatus( tr( "Symmetrize: result would exceed the 65,535-vertex limit" ) );
			return;
		}

		model->setState( BaseModel::Processing );
		// 1) compact away the discarded side; snap plane verts onto the plane
		QVector<int> remap( nv, -1 );
		int j = 0;
		for ( int i = 0; i < nv; i++ ) {
			if ( cls.at( i ) == Discard )
				continue;
			if ( j != i )
				tlCopyItemValues( model, model->getIndex( iVD, i ), model->getIndex( iVD, j ) );
			if ( cls.at( i ) == Plane ) {
				Vector3 p = pos.at( i );
				p[axis] = 0.0f;
				tlSetVertexLocal( model, iS, j, p );
			}
			remap[i] = j++;
		}
		// 2) mirrored copies of the kept-side verts
		QVector<int> mirrorOf( nv, -1 );
		model->set<int>( iS, "Num Vertices", j + mirrorCount );
		model->updateArraySize( iVD );
		int mi = j;
		for ( int i = 0; i < nv; i++ ) {
			if ( cls.at( i ) != Keep )
				continue;
			tlCopyItemValues( model, model->getIndex( iVD, remap.at( i ) ), model->getIndex( iVD, mi ) );
			Vector3 p = pos.at( i );
			p[axis] = -p[axis];
			tlSetVertexLocal( model, iS, mi, p );
			for ( const char * attr : { "Normal", "Tangent" } ) {
				QModelIndex row = model->getIndex( iVD, mi );
				if ( !model->getItem( row, attr ) )
					continue;
				Vector3 n = model->get<Vector3>( row, attr );
				n[axis] = -n[axis];
				model->set<ByteVector3>( row, attr, n );
			}
			mirrorOf[i] = mi++;
		}
		// 3) triangles: kept-side tris survive; crossing tris are dropped (v1,
		//    no bisection); mirrored copies with flipped winding
		QVector<Triangle> out;
		out.reserve( tv.size() * 2 );
		for ( const Triangle & tr : std::as_const( tv ) ) {
			if ( cls.at( tr[0] ) == Discard || cls.at( tr[1] ) == Discard
				|| cls.at( tr[2] ) == Discard )
				continue;
			out.append( Triangle( quint16( remap[tr[0]] ), quint16( remap[tr[1]] ),
				quint16( remap[tr[2]] ) ) );
			// mirror (plane verts map to themselves); skip tris fully on the plane
			const int m0 = ( cls.at( tr[0] ) == Keep ) ? mirrorOf[tr[0]] : remap[tr[0]];
			const int m1 = ( cls.at( tr[1] ) == Keep ) ? mirrorOf[tr[1]] : remap[tr[1]];
			const int m2 = ( cls.at( tr[2] ) == Keep ) ? mirrorOf[tr[2]] : remap[tr[2]];
			if ( cls.at( tr[0] ) == Keep || cls.at( tr[1] ) == Keep || cls.at( tr[2] ) == Keep )
				out.append( Triangle( quint16( m0 ), quint16( m2 ), quint16( m1 ) ) );
		}
		model->set<int>( iS, "Num Triangles", out.size() );
		model->updateArraySize( iT );
		for ( int t = 0; t < out.size(); t++ )
			model->set<Triangle>( model->getIndex( iT, t ), out.at( t ) );
		if ( stride > 0 )
			model->set<int>( iS, "Data Size", ( j + mirrorCount ) * stride + out.size() * 6 );
		QSet<int> planeVerts;
		for ( int i = 0; i < nv; i++ )
			if ( cls.at( i ) == Plane && remap.at( i ) >= 0 )
				planeVerts << remap.at( i );
		tlRecalcNormalsSubset( model, iS, planeVerts );
		tlUpdateBounds( model, iS );
		model->restoreState();
		model->dataChanged( QModelIndex( iS ), QModelIndex( iS ) );
	};

	if ( !model->undoStack )
		return;
	const QVector<PickedElement> seed = pickedElems;
	const int base = model->undoStack->index();
	model->undoStack->push( new TlShapeStateCommand( model, iShape, tr( "Symmetrize" ),
		[applySymmetrize]() { applySymmetrize( 0, 0.001f ); } ) );
	pickedElems.clear();
	modelChanged();
	lastOpExRerun = [this, pShape, applySymmetrize]( const QVector<TlOpParam> & ps ) {
		QModelIndex iS( pShape );
		if ( !iS.isValid() )
			return;
		const int axisMode = std::clamp( int( ps.value( 0 ).value + 0.5 ), 0, 5 );
		const float mergeDist = float( ps.value( 1 ).value );
		model->undoStack->push( new TlShapeStateCommand( model, iS, tr( "Symmetrize" ),
			[applySymmetrize, axisMode, mergeDist]() { applySymmetrize( axisMode, mergeDist ); } ) );
		pickedElems.clear();
		modelChanged();
	};
	QVector<TlOpParam> ps( 2 );
	ps[0].label = tr( "Direction" );
	ps[0].type = TlOpParam::Enum;
	ps[0].value = 0.0;
	ps[0].enumNames = QStringList()
		<< QStringLiteral( "+X → −X" ) << QStringLiteral( "−X → +X" )
		<< QStringLiteral( "+Y → −Y" ) << QStringLiteral( "−Y → +Y" )
		<< QStringLiteral( "+Z → −Z" ) << QStringLiteral( "−Z → +Z" );
	ps[1].label = tr( "Merge Distance" );
	ps[1].type = TlOpParam::Float;
	ps[1].value = 0.001;
	ps[1].mn = 0.0;
	ps[1].mx = 10.0;
	ps[1].step = 0.001;
	ps[1].decimals = 4;
	armOperatorPanelEx( tr( "Symmetrize" ), ps, model->undoStack->index() - base, seed );
	emit gizmoStatus( tr( "Symmetrized (crossing triangles are dropped, not bisected — v1)" ) );
}

// ---------------------------------------------------------------------------
// Add Primitive (Shift+A, object mode)

struct TlPrimVert
{
	Vector3 pos, nrm;
	Vector2 uv;
};

static void tlMakePrimitive( int kind, float size, int segs,
	QVector<TlPrimVert> & verts, QVector<Triangle> & tris )
{
	verts.clear();
	tris.clear();
	const float h = size * 0.5f;
	auto quad = [&]( int a, int b, int c, int d ) {
		tris.append( Triangle( quint16( a ), quint16( b ), quint16( c ) ) );
		tris.append( Triangle( quint16( a ), quint16( c ), quint16( d ) ) );
	};
	if ( kind == 0 ) {
		// plane on XY, +Z normal
		const Vector3 n( 0, 0, 1 );
		verts.append( { Vector3( -h, -h, 0 ), n, Vector2( 0, 1 ) } );
		verts.append( { Vector3( h, -h, 0 ), n, Vector2( 1, 1 ) } );
		verts.append( { Vector3( h, h, 0 ), n, Vector2( 1, 0 ) } );
		verts.append( { Vector3( -h, h, 0 ), n, Vector2( 0, 0 ) } );
		quad( 0, 1, 2, 3 );
	} else if ( kind == 1 ) {
		// cube: per-face verts for hard normals The +-Y pair is { 2, 0 }, not { 0, 2 }: each face winds CCW in
		// its own (u, v) plane, so u x v must BE the outward normal.
		static const int axes[6][2] = { { 0, 1 }, { 0, 1 }, { 2, 0 }, { 2, 0 }, { 1, 2 }, { 1, 2 } };
		static const int naxis[6] = { 2, 2, 1, 1, 0, 0 };
		static const float nsign[6] = { 1, -1, 1, -1, 1, -1 };
		for ( int f = 0; f < 6; f++ ) {
			Vector3 n;
			n[naxis[f]] = nsign[f];
			const int u = axes[f][0], v = axes[f][1];
			const int base = verts.size();
			for ( int k = 0; k < 4; k++ ) {
				static const float cu[4] = { -1, 1, 1, -1 };
				static const float cv[4] = { -1, -1, 1, 1 };
				Vector3 p;
				p[naxis[f]] = nsign[f] * h;
				p[u] = cu[k] * h;
				p[v] = cv[k] * h;
				verts.append( { p, n, Vector2( ( cu[k] + 1 ) * 0.5f, ( 1 - cv[k] ) * 0.5f ) } );
			}
			// consistent outward winding: flip for the negative faces
			if ( nsign[f] > 0 )
				quad( base, base + 1, base + 2, base + 3 );
			else
				quad( base, base + 3, base + 2, base + 1 );
		}
	} else if ( kind == 2 ) {
		// cylinder along Z: split side verts (radial normals) + two caps
		const int n = std::clamp( segs, 3, 64 );
		for ( int i = 0; i <= n; i++ ) {
			const float ang = float( i % n ) / float( n ) * 6.2831853f;
			const Vector3 dir( std::cos( ang ), std::sin( ang ), 0.0f );
			const float u = float( i ) / float( n );
			verts.append( { dir * h + Vector3( 0, 0, -h ), dir, Vector2( u, 1 ) } );
			verts.append( { dir * h + Vector3( 0, 0, h ), dir, Vector2( u, 0 ) } );
		}
		for ( int i = 0; i < n; i++ )
			quad( i * 2, ( i + 1 ) * 2, ( i + 1 ) * 2 + 1, i * 2 + 1 );
		for ( int cap = 0; cap < 2; cap++ ) {
			const float z = cap ? h : -h;
			const Vector3 nn( 0, 0, cap ? 1.0f : -1.0f );
			const int center = verts.size();
			verts.append( { Vector3( 0, 0, z ), nn, Vector2( 0.5f, 0.5f ) } );
			const int rim = verts.size();
			for ( int i = 0; i < n; i++ ) {
				const float ang = float( i ) / float( n ) * 6.2831853f;
				const Vector3 dir( std::cos( ang ), std::sin( ang ), 0.0f );
				verts.append( { dir * h + Vector3( 0, 0, z ), nn,
					Vector2( 0.5f + dir[0] * 0.5f, 0.5f - dir[1] * 0.5f ) } );
			}
			for ( int i = 0; i < n; i++ ) {
				if ( cap )
					tris.append( Triangle( quint16( center ), quint16( rim + i ),
						quint16( rim + ( i + 1 ) % n ) ) );
				else
					tris.append( Triangle( quint16( center ), quint16( rim + ( i + 1 ) % n ),
						quint16( rim + i ) ) );
			}
		}
	} else {
		// UV sphere: (u+1) x (v+1) grid, radial normals
		const int su = std::clamp( segs, 3, 64 );
		const int sV = std::clamp( segs / 2, 2, 32 );
		for ( int r = 0; r <= sV; r++ ) {
			const float theta = float( r ) / float( sV ) * 3.14159265f;
			for ( int i = 0; i <= su; i++ ) {
				const float phi = float( i % su ) / float( su ) * 6.2831853f;
				const Vector3 dir( std::sin( theta ) * std::cos( phi ),
					std::sin( theta ) * std::sin( phi ), std::cos( theta ) );
				verts.append( { dir * h, dir,
					Vector2( float( i ) / float( su ), float( r ) / float( sV ) ) } );
			}
		}
		const int stride = su + 1;
		for ( int r = 0; r < sV; r++ )
			for ( int i = 0; i < su; i++ ) {
				const int a = r * stride + i, b = a + 1;
				const int c = a + stride, d = b + stride;
				if ( r > 0 )
					tris.append( Triangle( quint16( a ), quint16( b ), quint16( d ) ) );
				if ( r < sV - 1 )
					tris.append( Triangle( quint16( a ), quint16( d ), quint16( c ) ) );
			}
	}
}

void GLView::addPrimitive( int kind )
{
	if ( !model || editMode ) {
		emit gizmoStatus( tr( "Add Primitive works in object mode" ) );
		return;
	}
	// template: the active BSTriShape provides the vertex layout + material
	int tmpl = -1;
	if ( objActive >= 0
		&& model->blockInherits( model->getBlockIndex( objActive ), "BSTriShape" ) )
		tmpl = objActive;
	else
		for ( int b = 0; b < model->getBlockCount() && tmpl < 0; b++ )
			if ( model->blockInherits( model->getBlockIndex( b ), "BSTriShape" ) )
				tmpl = b;
	if ( tmpl < 0 ) {
		emit gizmoStatus( tr( "Add Primitive needs an existing BSTriShape as a layout/material template" ) );
		return;
	}
	if ( model->getLink( model->getBlockIndex( tmpl ), "Skin" ) >= 0 ) {
		emit gizmoStatus( tr( "Add Primitive: pick an unskinned template shape (this one is skinned)" ) );
		return;
	}
	static const char * primNames[4] = {
		QT_TR_NOOP( "Plane" ), QT_TR_NOOP( "Cube" ),
		QT_TR_NOOP( "Cylinder" ), QT_TR_NOOP( "Sphere" )
	};
	const Vector3 at = cursorPos;

	auto applyAdd = [this, tmpl, kind, at]( float size, int segs ) {
		// in-place undo: the primitive only APPENDS blocks (clone + props);
		// undo removes them and prunes the null child link
		auto parents = std::make_shared<QVector<int>>();
		auto madeShape = std::make_shared<int>( -1 );
		auto createPrim = [this, tmpl, kind, at, size, segs, parents, madeShape]() {
			*madeShape = -1;
			int newBlock = tlCloneShapeWithProps( model, tmpl );
			if ( newBlock < 0 )
				return;
			QModelIndex iNew = model->getBlockIndex( newBlock );
			const int parentNum = model->getParent( tmpl );
			if ( parentNum >= 0 ) {
				blockLink( model, model->getBlockIndex( parentNum ), iNew );
				parents->append( parentNum );
			}
			model->set<QString>( iNew, "Name",
				tlUniqueNodeName( model, tr( primNames[std::clamp( kind, 0, 3 )] ) ) );
			model->set<Vector3>( iNew, "Translation", at );

			QVector<TlPrimVert> pv;
			QVector<Triangle> pt;
			tlMakePrimitive( kind, size, segs, pv, pt );
			QModelIndex iVD = model->getIndex( iNew, "Vertex Data" );
			QModelIndex iT = model->getIndex( iNew, "Triangles" );
			const int oldNV = model->get<int>( iNew, "Num Vertices" );
			const int oldNT = model->get<int>( iNew, "Num Triangles" );
			const int ds = model->get<int>( iNew, "Data Size" );
			const int stride = ( oldNV > 0 ) ? ( ds - oldNT * 6 ) / oldNV : 0;
			model->setState( BaseModel::Processing );
			model->set<int>( iNew, "Num Vertices", pv.size() );
			model->updateArraySize( iVD );
			for ( int i = 0; i < pv.size(); i++ ) {
				QModelIndex row = model->getIndex( iVD, i );
				tlSetVertexLocal( model, iNew, i, pv.at( i ).pos );
				if ( model->getItem( row, "Normal" ) )
					model->set<ByteVector3>( row, "Normal", pv.at( i ).nrm );
				if ( model->getItem( row, "Tangent" ) ) {
					// any stable perpendicular will do until a real tangent pass
					Vector3 t = Vector3::crossproduct( pv.at( i ).nrm, Vector3( 0, 0, 1 ) );
					if ( t.squaredLength() < 1.0e-6f )
						t = Vector3( 1, 0, 0 );
					t.normalize();
					model->set<ByteVector3>( row, "Tangent", t );
				}
				if ( model->getItem( row, "UV" ) )
					model->set<HalfVector2>( row, "UV", HalfVector2( pv.at( i ).uv ) );
			}
			model->set<int>( iNew, "Num Triangles", pt.size() );
			model->updateArraySize( iT );
			for ( int t = 0; t < pt.size(); t++ )
				model->set<Triangle>( model->getIndex( iT, t ), pt.at( t ) );
			if ( stride > 0 )
				model->set<int>( iNew, "Data Size", pv.size() * stride + pt.size() * 6 );
			tlUpdateBounds( model, iNew );
			model->restoreState();
			*madeShape = newBlock;
		};
		if ( model->undoStack )
			model->undoStack->push( new TlBlockAppendCommand( model,
				tr( "Add %1" ).arg( tr( primNames[std::clamp( kind, 0, 3 )] ) ), createPrim, parents ) );
		else
			createPrim();
		if ( *madeShape >= 0 ) {
			modelChanged();
			syncObjectSelection( *madeShape );
			emit clicked( model->getBlockIndex( *madeShape ) );
		}
	};
	if ( !model->undoStack )
		return;
	const int base = model->undoStack->index();
	applyAdd( 1.0f, 16 );
	lastOpExRerun = [applyAdd]( const QVector<TlOpParam> & ps ) {
		applyAdd( float( ps.value( 0 ).value ), int( ps.value( 1 ).value + 0.5 ) );
	};
	QVector<TlOpParam> ps( 2 );
	ps[0].label = tr( "Size" );
	ps[0].type = TlOpParam::Float;
	ps[0].value = 1.0;
	ps[0].mn = 0.001;
	ps[0].mx = 10000.0;
	ps[0].step = 0.1;
	ps[0].decimals = 3;
	ps[1].label = tr( "Segments" );
	ps[1].type = TlOpParam::Int;
	ps[1].value = 16.0;
	ps[1].mn = 3.0;
	ps[1].mx = 64.0;
	ps[1].step = 1.0;
	armOperatorPanelEx( tr( "Add %1" ).arg( tr( primNames[std::clamp( kind, 0, 3 )] ) ), ps,
		model->undoStack->index() - base, pickedElems );
	emit gizmoStatus( tr( "Added %1 at the 3D cursor (Size / Segments in the panel)" )
		.arg( tr( primNames[std::clamp( kind, 0, 3 )] ) ) );
}

void GLView::showSpecialsMenu()
{
	if ( !model )
		return;
	const bool anyPaint = riggingWeightPaintModeActive() || vertexPaintModeActive()
		|| segmentPaintModeActive();
	AutoCloseMenu m;
	// the modal transforms head the quick menu in both modes (not while painting)
	if ( !anyPaint ) {
		m.addSection( tr( "Transform" ) );
		populateTransformMenu( &m );
	}
	if ( editMode ) {
		const bool hasSel = !pickedElems.isEmpty();
		m.addSection( tr( "Specials" ) );
		QAction * aSubd = m.addAction( tr( "Subdivide" ) );
		QAction * aSmooth = m.addAction( tr( "Smooth Vertices…" ) );
		QAction * aMerge = m.addAction( tr( "Merge…" ) );
		QAction * aDoubles = m.addAction( tr( "Remove Doubles…" ) );
		QAction * aDissolve = m.addAction( tr( "Dissolve Vertices" ) );
		m.addSeparator();
		QAction * aExtrude = m.addAction( tr( "Extrude Region…" ) );
		QAction * aFill = m.addAction( tr( "Make Face / Fill / Bridge…" ) );
		QAction * aInset = m.addAction( tr( "Inset Faces…" ) );
		QAction * aSlide = m.addAction( tr( "Edge Slide…" ) );
		QAction * aT2Q = m.addAction( tr( "Tris to Quads" ) );
		QAction * aTriang = m.addAction( tr( "Triangulate Faces" ) );
		m.addSeparator();
		QAction * aFlip = m.addAction( tr( "Flip Normals" ) );
		QAction * aRecalc = m.addAction( tr( "Recalculate Normals" ) );
		QAction * aSym = m.addAction( tr( "Symmetrize…" ) );
		m.addSeparator();
		QAction * aHide = m.addAction( tr( "Hide Selection" ) );
		QAction * aReveal = m.addAction( tr( "Reveal All" ) );
		QAction * aInvert = m.addAction( tr( "Invert Selection" ) );
		for ( QAction * a : { aSubd, aSmooth, aMerge, aDoubles, aDissolve, aExtrude,
			aFill, aInset, aSlide, aT2Q, aTriang, aFlip, aRecalc, aHide } )
			a->setEnabled( hasSel );
		QAction * r = m.exec( QCursor::pos() );
		if ( r == aSubd )
			subdivideSelection();
		else if ( r == aSmooth )
			smoothVertices();
		else if ( r == aMerge )
			showMergeMenu();
		else if ( r == aDoubles )
			mergeVertices( 2, lastMergeDistance );
		else if ( r == aDissolve )
			dissolveVerts();
		else if ( r == aExtrude )
			extrudeRegion();
		else if ( r == aFill )
			makeFace();
		else if ( r == aInset )
			insetRegion();
		else if ( r == aSlide )
			edgeSlide();
		else if ( r == aT2Q )
			trisToQuads();
		else if ( r == aTriang )
			triangulateSelection( 0 );
		else if ( r == aFlip )
			flipSelectedFaces();
		else if ( r == aRecalc )
			recalcSelectedNormals();
		else if ( r == aSym )
			symmetrizeShape();
		else if ( r == aHide )
			hideSelectedElements();
		else if ( r == aReveal )
			unhideAllElements();
		else if ( r == aInvert )
			invertSelection();
	} else {
		const bool hasSel = !objSelection.isEmpty();
		m.addSection( tr( "Specials" ) );
		QAction * aAdd = m.addAction( tr( "Add Primitive…" ) );
		QAction * aDup = m.addAction( tr( "Duplicate" ) );
		QAction * aJoin = m.addAction( tr( "Join" ) );
		m.addSeparator();
		QAction * aSnap = m.addAction( tr( "Snap…" ) );
		QAction * aOrigin = m.addAction( tr( "Set Origin…" ) );
		aDup->setEnabled( hasSel );
		aJoin->setEnabled( objSelection.size() > 1 );
		QAction * r = m.exec( QCursor::pos() );
		if ( r == aAdd )
			showAddPrimitiveMenu();
		else if ( r == aDup )
			duplicateSelection();
		else if ( r == aJoin )
			joinSelectedObjects();
		else if ( r == aSnap )
			showSnapMenu();
		else if ( r == aOrigin )
			showSetOriginMenu();
	}
}

void GLView::showAddPrimitiveMenu()
{
	if ( !model || editMode )
		return;
	AutoCloseMenu m;
	m.addSection( tr( "Add Primitive" ) );
	QAction * aPlane = m.addAction( tr( "Plane" ) );
	QAction * aCube = m.addAction( tr( "Cube" ) );
	QAction * aCyl = m.addAction( tr( "Cylinder" ) );
	QAction * aSph = m.addAction( tr( "UV Sphere" ) );
	QAction * r = m.exec( QCursor::pos() );
	if ( r == aPlane )
		addPrimitive( 0 );
	else if ( r == aCube )
		addPrimitive( 1 );
	else if ( r == aCyl )
		addPrimitive( 2 );
	else if ( r == aSph )
		addPrimitive( 3 );
}

void GLView::populateTransformMenu( QMenu * m )
{
	m->addAction( tr( "Move\tG" ), this, [this]() { startModalTransform( 1 ); } );
	m->addAction( tr( "Rotate\tR" ), this, [this]() { startModalTransform( 2 ); } );
	m->addAction( tr( "Scale\tS" ), this, [this]() { startModalTransform( 3 ); } );
}

void GLView::populateSelectMenu( QMenu * m )
{
	if ( !model )
		return;
	m->addAction( tr( "All\tA" ), this, [this]() { selectAll( 1 ); } );
	m->addAction( tr( "None" ), this, [this]() { selectAll( 2 ); } );
	m->addAction( tr( "Invert\tCtrl+I" ), this, [this]() { invertSelection(); } );
	if ( editMode )
		m->addAction( tr( "Checker Deselect…" ), this,
			[this]() { checkerDeselect(); } )->setEnabled( pickedElems.size() >= 2 );
	m->addSeparator();
	m->addAction( tr( "Box Select\tB" ), this, [this]() { beginBoxSelect(); } );
	m->addAction( tr( "Circle Select\tC" ), this, [this]() { beginCircleSelect(); } );
	if ( editMode ) {
		const bool hasSel = !pickedElems.isEmpty();
		m->addSeparator();
		m->addAction( tr( "Select More\tCtrl+=" ), this,
			[this]() { selectMoreLess( true ); } )->setEnabled( hasSel );
		m->addAction( tr( "Select Less\tCtrl+-" ), this,
			[this]() { selectMoreLess( false ); } )->setEnabled( hasSel );
		m->addSeparator();
		m->addAction( tr( "Select Linked\tCtrl+L" ), this,
			[this]() { selectLinked( false ); } )->setEnabled( hasSel );
		// grow across faces within the sharpness angle; the redo panel that
		// pops up afterwards lets you readjust the angle live
		m->addAction( tr( "Select Linked by Angle…\tCtrl+Alt+Shift+F" ), this, [this]() {
			selectLinked( true, ( lastOpKind == 2 ) ? lastOpParam : 30.0f );
		} )->setEnabled( hasSel );
	}
}

void GLView::populateAddMenu( QMenu * m )
{
	if ( !model )
		return;
	m->addAction( tr( "Plane" ), this, [this]() { addPrimitive( 0 ); } );
	m->addAction( tr( "Cube" ), this, [this]() { addPrimitive( 1 ); } );
	m->addAction( tr( "Cylinder" ), this, [this]() { addPrimitive( 2 ); } );
	m->addAction( tr( "UV Sphere" ), this, [this]() { addPrimitive( 3 ); } );
}

void GLView::populateObjectMenu( QMenu * m )
{
	if ( !model )
		return;
	const bool hasSel = !objSelection.isEmpty();
	populateTransformMenu( m->addMenu( tr( "Transform" ) ) );
	m->addSeparator();
	m->addAction( tr( "Snap…\tShift+S" ), this, [this]() { showSnapMenu(); } );
	m->addAction( tr( "Set Origin…\tShift+Ctrl+Alt+C" ), this, [this]() { showSetOriginMenu(); } );
	m->addSeparator();
	m->addAction( tr( "Duplicate\tShift+D" ), this,
		[this]() { duplicateSelection(); } )->setEnabled( hasSel );
	m->addAction( tr( "Join\tCtrl+J" ), this,
		[this]() { joinSelectedObjects(); } )->setEnabled( objSelection.size() >= 2 );
	// half the triangles to start with, then scrub the ratio in the redo panel —
	// the right value is "however much still looks like the mesh", which is a
	// thing you find by dragging rather than by typing a number first
	m->addAction( tr( "Decimate…\tCtrl+Shift+D" ), this,
		[this]() { decimateSelectedObjects( 0.5f ); } )->setEnabled( hasSel );
	m->addAction( tr( "Delete\tX" ), this,
		[this]() { deleteSelectedObjects(); } )->setEnabled( hasSel );
	QMenu * mPar = m->addMenu( tr( "Parent" ) );
	mPar->addAction( tr( "Set Parent…\tCtrl+P" ), this,
		[this]() { showParentMenu(); } )->setEnabled( hasSel );
	mPar->addAction( tr( "Clear Parent…\tAlt+P" ), this,
		[this]() { showClearParentMenu(); } )->setEnabled( hasSel );
	m->addSeparator();
	QMenu * mVis = m->addMenu( tr( "Show/Hide" ) );
	mVis->addAction( tr( "Hide\tH" ), this, [this]() { hideSelected(); } )->setEnabled( hasSel );
	mVis->addAction( tr( "Unhide All\tAlt+H" ), this, [this]() { unhideAll(); } );
}

void GLView::populateMeshMenu( QMenu * m )
{
	if ( !model )
		return;
	const bool hasSel = !pickedElems.isEmpty();
	populateTransformMenu( m->addMenu( tr( "Transform" ) ) );
	m->addSeparator();
	m->addAction( tr( "Snap…\tShift+S" ), this, [this]() { showSnapMenu(); } );
	m->addAction( tr( "Set Origin…\tShift+Ctrl+Alt+C" ), this, [this]() { showSetOriginMenu(); } );
	m->addSeparator();
	m->addAction( tr( "Extrude Region…\tE" ), this,
		[this]() { extrudeRegion(); } )->setEnabled( hasSel );
	m->addAction( tr( "Duplicate\tShift+D" ), this,
		[this]() { duplicateElements(); } )->setEnabled( hasSel );
	m->addAction( tr( "Separate…\tP" ), this,
		[this]() { showSeparateMenu(); } )->setEnabled( hasSel );
	m->addAction( tr( "Symmetrize…" ), this, [this]() { symmetrizeShape(); } );
	QMenu * mNorm = m->addMenu( tr( "Normals" ) );
	mNorm->addAction( tr( "Flip" ), this,
		[this]() { flipSelectedFaces(); } )->setEnabled( hasSel );
	mNorm->addAction( tr( "Recalculate" ), this,
		[this]() { recalcSelectedNormals(); } )->setEnabled( hasSel );
	m->addSeparator();
	QAction * aDecal = m->addAction( tr( "Create Floating Decal…" ), this,
		[this]() { createFloatingDecal(); } );
	aDecal->setEnabled( hasSel );
	aDecal->setToolTip( tr( "Copy selected faces to a separate shape and offset them along their normals" ) );
	m->addSeparator();
	QMenu * mVis = m->addMenu( tr( "Show/Hide" ) );
	mVis->addAction( tr( "Hide Selection\tH" ), this,
		[this]() { hideSelectedElements(); } )->setEnabled( hasSel );
	mVis->addAction( tr( "Unhide All\tAlt+H" ), this, [this]() { unhideAllElements(); } );
	m->addSeparator();
	m->addAction( tr( "Split\tY" ), this,
		[this]() { splitSelection(); } )->setEnabled( hasSel );
	m->addAction( tr( "Delete…\tX" ), this,
		[this]() { showDeleteMenu(); } )->setEnabled( hasSel );
	m->addSeparator();
	// Blender's Mirror Editing: modal transforms also move the unselected mirror
	// partner of each vertex (paired by position across the chosen axis plane)
	QMenu * mirrorMenu = m->addMenu( tr( "Mirror Editing" ) );
	QAction * aMirror = mirrorMenu->addAction( tr( "Enabled" ) );
	aMirror->setCheckable( true );
	aMirror->setChecked( mirrorEditing );
	connect( aMirror, &QAction::toggled, this, [this]( bool on ) {
		mirrorEditing = on;
		QSettings settings;
		settings.setValue( "GLView/Edit/MirrorX", on );
		emit gizmoStatus( on ? tr( "Mirror editing ON (position-paired)" )
			: tr( "Mirror editing off" ) );
	} );
	mirrorMenu->addSeparator();
	QActionGroup * mirrorAxisGrp = new QActionGroup( mirrorMenu );
	static const char * axisLbl[3] = { "X axis", "Y axis", "Z axis" };
	for ( int a = 0; a < 3; a++ ) {
		QAction * aa = mirrorMenu->addAction( tr( axisLbl[a] ) );
		aa->setCheckable( true );
		aa->setChecked( mirrorAxis == a );
		mirrorAxisGrp->addAction( aa );
		connect( aa, &QAction::triggered, this, [this, a]() {
			setMirrorAxis( a );
			emit gizmoStatus( tr( "Mirror axis: %1" ).arg( QLatin1String( axisLbl[a] ) ) );
		} );
	}
	// proportional editing quick access (also O / Shift+O)
	m->addSeparator();
	QAction * aProp = m->addAction( tr( "Proportional Editing (O)" ) );
	aProp->setCheckable( true );
	aProp->setChecked( proportionalEdit );
	connect( aProp, &QAction::toggled, this, [this]( bool on ) { setProportionalEdit( on ); } );
}

void GLView::populateVertexMenu( QMenu * m )
{
	if ( !model )
		return;
	const bool hasSel = !pickedElems.isEmpty();
	m->addAction( tr( "Merge…\tM" ), this,
		[this]() { showMergeMenu(); } )->setEnabled( hasSel );
	m->addAction( tr( "Remove Doubles…" ), this, [this]() {
		mergeVertices( 2, lastMergeDistance );
	} )->setEnabled( hasSel );
	m->addSeparator();
	m->addAction( tr( "Smooth Vertices…" ), this,
		[this]() { smoothVertices(); } )->setEnabled( hasSel );
	m->addAction( tr( "Dissolve Vertices\tCtrl+X" ), this,
		[this]() { dissolveVerts(); } )->setEnabled( hasSel );
	m->addSeparator();
	m->addAction( tr( "Bevel…\tCtrl+B" ), this,
		[this]() { bevelSelection(); } )->setEnabled( hasSel );
	m->addAction( tr( "Rip Vertices\tV" ), this,
		[this]() { ripSelection(); } )->setEnabled( hasSel );
}

void GLView::populateEdgeMenu( QMenu * m )
{
	if ( !model )
		return;
	const bool hasSel = !pickedElems.isEmpty();
	m->addAction( tr( "Loop Cut…\tCtrl+R" ), this, [this]() { loopCut(); } );
	m->addAction( tr( "Knife…\tK" ), this, [this]() { beginKnife(); } );
	m->addAction( tr( "Bevel…\tCtrl+B" ), this,
		[this]() { bevelSelection(); } )->setEnabled( hasSel );
	m->addAction( tr( "Subdivide" ), this,
		[this]() { subdivideSelection(); } )->setEnabled( hasSel );
	m->addAction( tr( "Edge Slide…\tShift+V" ), this,
		[this]() { edgeSlide(); } )->setEnabled( hasSel );
}

void GLView::populateFaceMenu( QMenu * m )
{
	if ( !model )
		return;
	const bool hasSel = !pickedElems.isEmpty();
	m->addAction( tr( "Extrude Region…\tE" ), this,
		[this]() { extrudeRegion(); } )->setEnabled( hasSel );
	m->addAction( tr( "Inset Faces…\tI" ), this,
		[this]() { insetRegion(); } )->setEnabled( hasSel );
	m->addAction( tr( "Make Face / Fill / Bridge…\tF" ), this,
		[this]() { makeFace(); } )->setEnabled( hasSel );
	m->addSeparator();
	m->addAction( tr( "Tris to Quads\tAlt+J" ), this,
		[this]() { trisToQuads(); } )->setEnabled( hasSel );
	QMenu * mTri = m->addMenu( tr( "Triangulate Faces" ) );
	mTri->setEnabled( hasSel );
	mTri->addAction( tr( "Keep Diagonals\tCtrl+T" ), this,
		[this]() { triangulateSelection( 0 ); } );
	mTri->addAction( tr( "Beauty (max-min angle)" ), this,
		[this]() { triangulateSelection( 1 ); } );
	mTri->addAction( tr( "Shortest Diagonal" ), this,
		[this]() { triangulateSelection( 2 ); } );
	mTri->addAction( tr( "Longest Diagonal" ), this,
		[this]() { triangulateSelection( 3 ); } );
}

void GLView::populatePaintMenu( QMenu * m )
{
	if ( !model )
		return;
	const bool weightPaint = riggingWeightPaintModeActive();
	const bool segmentPaint = segmentPaintModeActive();
	const bool hasSel = !pickedElems.isEmpty();
	if ( weightPaint ) {
		m->addAction( tr( "Fill Selected Weight\tCtrl+X" ), this,
			[this]() { fillRiggingWeightSelection(); } )->setEnabled( hasSel );
		m->addSeparator();
	} else if ( segmentPaint ) {
		m->addAction( tr( "Apply Segment Brush to Selection\tCtrl+X" ), this,
			[this]() { fillSegmentPaintSelection(); } )->setEnabled( hasSel );
		m->addSeparator();
	}
	m->addAction( tr( "Hide Selection\tH" ), this,
		[this]() { hideSelectedElements(); } )->setEnabled( hasSel );
	m->addAction( tr( "Unhide All\tAlt+H" ), this, [this]() { unhideAllElements(); } );
}

static QVector<int> tlNiNodeParents( NifModel * nif, int child )
{
	QVector<int> parents;
	if ( !nif || child < 0 )
		return parents;
	for ( int b = 0; b < nif->getBlockCount(); b++ ) {
		QModelIndex iNode = nif->getBlockIndex( b );
		if ( !nif->blockInherits( iNode, "NiNode" ) )
			continue;
		if ( nif->getLinkArray( nif->getIndex( iNode, "Children" ) ).contains( child ) )
			parents.append( b );
	}
	return parents;
}

static bool tlSceneDescendantContains( NifModel * nif, int root, int wanted, QSet<int> & visited )
{
	if ( root == wanted )
		return true;
	if ( !nif || root < 0 || visited.contains( root ) )
		return false;
	visited.insert( root );
	QModelIndex iRoot = nif->getBlockIndex( root );
	if ( !nif->blockInherits( iRoot, "NiNode" ) )
		return false;
	for ( int child : nif->getLinkArray( nif->getIndex( iRoot, "Children" ) ) )
		if ( tlSceneDescendantContains( nif, child, wanted, visited ) )
			return true;
	return false;
}

void GLView::showParentMenu()
{
	if ( editMode )
		return;
	AutoCloseMenu menu;
	menu.addSection( tr( "Set Parent" ) );
	QAction * keepWorld = menu.addAction( tr( "Object (Keep Transform)" ) );
	QAction * keepLocal = menu.addAction( tr( "Object (Keep Local Transform)" ) );
	menu.addSeparator();
	QAction * link = menu.addAction( tr( "Link to Additional Parent" ) );
	link->setToolTip( tr( "Keep existing parents and add another NiNode link; the local transform is shared" ) );
	QAction * chosen = menu.exec( QCursor::pos() );
	if ( chosen == keepWorld ) parentSelection( 0 );
	else if ( chosen == keepLocal ) parentSelection( 1 );
	else if ( chosen == link ) parentSelection( 2 );
}

void GLView::parentSelection( int mode )
{
	if ( !model || editMode || objSelection.isEmpty() ) {
		emit gizmoStatus( tr( "Set Parent needs one or more selected scene objects" ) );
		return;
	}

	int target = -1;
	if ( objSelection.size() > 1 && objActive >= 0
		&& model->blockInherits( model->getBlockIndex( objActive ), "NiNode" ) )
		target = objActive;

	if ( target < 0 ) {
		QStringList labels;
		QVector<int> blocks;
		for ( int b = 0; b < model->getBlockCount(); b++ ) {
			QModelIndex iBlock = model->getBlockIndex( b );
			if ( !model->blockInherits( iBlock, "NiNode" ) )
				continue;
			QString name = model->resolveString( iBlock, "Name" );
			if ( name.isEmpty() ) name = tr( "Unnamed NiNode" );
			labels.append( tr( "%1  [block %2]" ).arg( name ).arg( b ) );
			blocks.append( b );
		}
		if ( blocks.isEmpty() ) {
			emit gizmoStatus( tr( "This NIF contains no NiNode that can be used as a parent" ) );
			return;
		}
		bool ok = false;
		QString selected = QInputDialog::getItem( nullptr, tr( "Set Parent" ),
			tr( "Parent NiNode:" ), labels, 0, false, &ok );
		if ( !ok ) return;
		target = blocks.value( labels.indexOf( selected ), -1 );
	}

	QSet<int> children = objSelection;
	children.remove( target );
	QVector<int> validChildren;
	int incompatible = 0, cycles = 0;
	for ( int child : children ) {
		QModelIndex iChild = model->getBlockIndex( child );
		if ( !model->blockInherits( iChild, "NiAVObject" ) ) {
			incompatible++;
			continue;
		}
		QSet<int> visited;
		if ( tlSceneDescendantContains( model, child, target, visited ) ) {
			cycles++;
			continue;
		}
		validChildren.append( child );
	}
	if ( validChildren.isEmpty() ) {
		emit gizmoStatus( cycles ? tr( "Set Parent refused: the requested hierarchy would create a cycle" )
			: tr( "Select a compatible child object as well as the parent NiNode" ) );
		return;
	}

	auto worldTransform = [this]( int block ) {
		QModelIndex iBlock = model->getBlockIndex( block );
		if ( Node * node = scene->getNode( model, iBlock ) )
			return node->worldTrans();
		Transform local( model, iBlock );
		int parent = model->getParent( block );
		if ( parent >= 0 )
			if ( Node * parentNode = scene->getNode( model, model->getBlockIndex( parent ) ) )
				return parentNode->worldTrans() * local;
		return local;
	};
	QHash<int, Transform> oldWorld;
	for ( int child : validChildren )
		oldWorld.insert( child, worldTransform( child ) );
	Transform parentWorld = worldTransform( target );

	nifSnapshotOp( model, mode == 2 ? tr( "Link to additional parent" ) : tr( "Set parent" ), [&]() {
		for ( int child : validChildren ) {
			QModelIndex iChild = model->getBlockIndex( child );
			if ( mode != 2 ) {
				for ( int oldParent : tlNiNodeParents( model, child ) ) {
					delLink( model, model->getBlockIndex( oldParent ), QStringLiteral( "Children" ), child );
					if ( model->blockInherits( iChild, "NiDynamicEffect" ) )
						delLink( model, model->getBlockIndex( oldParent ), QStringLiteral( "Effects" ), child );
				}
			}
			blockLink( model, model->getBlockIndex( target ), iChild );
			if ( mode == 0 && Transform::canConstruct( model, iChild ) )
				( parentWorld.inverted() * oldWorld.value( child ) ).writeBack( model, iChild );
		}
	} );

	objSelection.insert( target );
	objActive = target;
	scene->currentBlock = model->getBlockIndex( target );
	scene->currentIndex = QModelIndex( scene->currentBlock );
	emit objectSelectionChanged();
	modelChanged();
	QString message = mode == 2
		? tr( "Linked %1 object(s) to an additional parent" ).arg( validChildren.size() )
		: tr( "Parented %1 object(s) to %2" ).arg( validChildren.size() ).arg( model->resolveString( model->getBlockIndex( target ), "Name" ) );
	if ( incompatible ) message += tr( "; skipped %1 incompatible block(s)" ).arg( incompatible );
	if ( cycles ) message += tr( "; skipped %1 cycle(s)" ).arg( cycles );
	emit gizmoStatus( message );
}

void GLView::showClearParentMenu()
{
	if ( editMode )
		return;
	AutoCloseMenu menu;
	menu.addSection( tr( "Clear Parent" ) );
	QAction * clear = menu.addAction( tr( "Clear Parent" ) );
	QAction * keep = menu.addAction( tr( "Clear and Keep Transform" ) );
	QAction * inverse = menu.addAction( tr( "Clear Parent Inverse" ) );
	inverse->setEnabled( false );
	inverse->setToolTip( tr( "NIF scene objects do not store Blender-style parent-inverse matrices" ) );
	QAction * chosen = menu.exec( QCursor::pos() );
	if ( chosen == clear ) clearParentSelection( false );
	else if ( chosen == keep ) clearParentSelection( true );
}

void GLView::clearParentSelection( bool keepWorld )
{
	if ( !model || editMode || objSelection.isEmpty() ) {
		emit gizmoStatus( tr( "Clear Parent needs selected scene objects" ) );
		return;
	}
	QVector<int> children;
	QHash<int, Transform> oldWorld;
	for ( int child : objSelection ) {
		QModelIndex iChild = model->getBlockIndex( child );
		if ( !model->blockInherits( iChild, "NiAVObject" ) || tlNiNodeParents( model, child ).isEmpty() )
			continue;
		children.append( child );
		if ( keepWorld ) {
			if ( Node * node = scene->getNode( model, iChild ) ) oldWorld.insert( child, node->worldTrans() );
			else oldWorld.insert( child, Transform( model, iChild ) );
		}
	}
	if ( children.isEmpty() ) {
		emit gizmoStatus( tr( "The selected objects have no NiNode parent links" ) );
		return;
	}

	nifSnapshotOp( model, keepWorld ? tr( "Clear parent and keep transform" ) : tr( "Clear parent" ), [&]() {
		for ( int child : children ) {
			QModelIndex iChild = model->getBlockIndex( child );
			for ( int parent : tlNiNodeParents( model, child ) ) {
				delLink( model, model->getBlockIndex( parent ), QStringLiteral( "Children" ), child );
				if ( model->blockInherits( iChild, "NiDynamicEffect" ) )
					delLink( model, model->getBlockIndex( parent ), QStringLiteral( "Effects" ), child );
			}
			if ( keepWorld && oldWorld.contains( child ) && Transform::canConstruct( model, iChild ) )
				oldWorld.value( child ).writeBack( model, iChild );
		}
	} );
	modelChanged();
	emit gizmoStatus( keepWorld
		? tr( "Cleared %1 parent link(s) and preserved world transforms" ).arg( children.size() )
		: tr( "Cleared %1 parent link(s)" ).arg( children.size() ) );
}

void GLView::createFloatingDecal( float offset )
{
	if ( !model || pickedElems.isEmpty() || ( !editMode && !opReapplying ) ) {
		emit gizmoStatus( tr( "Floating Decal needs selected faces in edit mode" ) );
		return;
	}

	const QVector<PickedElement> seed = pickedElems;
	QHash<int, QSet<int>> selectedVerts = pickedVertexRefs();
	QHash<int, QSet<int>> explicitFaces;
	for ( const PickedElement & pe : pickedElems )
		if ( pe.type == 3 && pe.shapeBlock >= 0 )
			explicitFaces[pe.shapeBlock].insert( pe.e0 );

	// Resolve vertex/edge selections to complete triangles.  This matches the
	// duplicate tool, while face mode remains the natural decal workflow.
	QHash<int, QSet<int>> facesByShape;
	QSet<int> shapes;
	for ( int sb : selectedVerts.keys() )
		shapes.insert( sb );
	for ( int sb : explicitFaces.keys() )
		shapes.insert( sb );
	for ( int sb : shapes ) {
		QModelIndex iShape = model->getBlockIndex( sb );
		if ( !model->blockInherits( iShape, "BSTriShape" ) )
			continue;
		QModelIndex iTris = model->getIndex( iShape, "Triangles" );
		int nt = std::min( model->get<int>( iShape, "Num Triangles" ), model->rowCount( iTris ) );
		const QSet<int> & sv = selectedVerts.value( sb );
		for ( int t = 0; t < nt; t++ ) {
			Triangle tri = model->get<Triangle>( model->getIndex( iTris, t ) );
			if ( explicitFaces.value( sb ).contains( t )
				|| ( !sv.isEmpty() && sv.contains( tri[0] ) && sv.contains( tri[1] ) && sv.contains( tri[2] ) ) )
				facesByShape[sb].insert( t );
		}
	}
	if ( facesByShape.isEmpty() ) {
		emit gizmoStatus( tr( "Floating Decal needs at least one complete selected face" ) );
		return;
	}

	QVector<int> newBlocks;
	QVector<DecalPreviewVert> previewVerts;
	int totalFaces = 0;
	nifSnapshotOp( model, tr( "Create Floating Decal" ), [&]() {
		for ( auto it = facesByShape.constBegin(); it != facesByShape.constEnd(); ++it ) {
			const int sb = it.key();
			const QSet<int> chosen = it.value();
			if ( chosen.isEmpty() )
				continue;
			int nNew = tlCloneShapeWithProps( model, sb );
			if ( nNew < 0 )
				continue;
			QModelIndex iNew = model->getBlockIndex( nNew );
			int parentNum = model->getParent( sb );
			if ( parentNum >= 0 )
				blockLink( model, model->getBlockIndex( parentNum ), iNew );

			QString srcName = model->get<QString>( model->getBlockIndex( sb ), "Name" );
			model->set<QString>( iNew, "Name", tlUniqueNodeName( model, srcName + QStringLiteral( "_Decal" ) ) );
			int kept = tlKeepTriangles( model, iNew, [&chosen]( int t ) { return chosen.contains( t ); } );
			if ( kept <= 0 )
				continue;

			QModelIndex iVD = model->getIndex( iNew, "Vertex Data" );
			QModelIndex iTris = model->getIndex( iNew, "Triangles" );
			int nv = model->rowCount( iVD );
			QVector<Vector3> geometricNormals( nv );
			QSet<int> usedVerts;
			for ( int t = 0; t < kept && t < model->rowCount( iTris ); t++ ) {
				Triangle tri = model->get<Triangle>( model->getIndex( iTris, t ) );
				Vector3 a, b, c;
				if ( !tlGetVertexLocal( model, iNew, tri[0], a )
					|| !tlGetVertexLocal( model, iNew, tri[1], b )
					|| !tlGetVertexLocal( model, iNew, tri[2], c ) )
					continue;
				Vector3 fn = Vector3::crossproduct( b - a, c - a );
				if ( fn.length() > 1.0e-8f )
					fn.normalize();
				for ( int k = 0; k < 3; k++ ) {
					int vi = tri[k];
					if ( vi >= 0 && vi < nv ) {
						usedVerts.insert( vi );
						geometricNormals[vi] += fn;
					}
				}
			}

			for ( int vi : usedVerts ) {
				Vector3 normal;
				QModelIndex iVert = model->getIndex( iVD, vi );
				if ( model->getIndex( iVert, "Normal" ).isValid() )
					normal = model->get<Vector3>( iVert, "Normal" );
				if ( normal.length() <= 1.0e-8f )
					normal = geometricNormals.value( vi );
				if ( normal.length() <= 1.0e-8f )
					continue;
				normal.normalize();
				Vector3 pos;
				if ( tlGetVertexLocal( model, iNew, vi, pos ) ) {
					previewVerts.append( DecalPreviewVert{ nNew, vi, pos, normal } );
					tlSetVertexLocal( model, iNew, vi, pos + normal * offset );
				}
			}
			tlUpdateBounds( model, iNew );
			newBlocks.append( nNew );
			totalFaces += kept;
		}
	} );

	if ( newBlocks.isEmpty() ) {
		emit gizmoStatus( tr( "No floating decal geometry was created" ) );
		return;
	}

	setEditMode( false );
	pickedElems.clear();
	objSelection.clear();
	for ( int b : newBlocks )
		objSelection.insert( b );
	objActive = newBlocks.last();
	scene->currentBlock = model->getBlockIndex( objActive );
	scene->currentIndex = QModelIndex( scene->currentBlock );
	emit objectSelectionChanged();
	emit clicked( scene->currentBlock );
	modelChanged();

	if ( !opReapplying ) {
		lastOpKind = 3;
		lastOpParam = offset;
		lastOpSeed = seed;
		lastDecalVerts = previewVerts;
		lastOpUndoIndex = model->undoStack ? model->undoStack->index() : -1;
		emit operatorPanel( 3, offset );
	}
	emit gizmoStatus( tr( "Created %1 floating decal face(s) in %2 separate shape(s) - assign the new shape its decal material" )
		.arg( totalFaces ).arg( newBlocks.size() ) );
}

void GLView::showSetOriginMenu()
{
	if ( !model || ( editMode ? editShapeBlocks.isEmpty() : objSelection.isEmpty() ) ) {
		emit gizmoStatus( tr( "Set Origin needs a mesh selected" ) );
		return;
	}
	AutoCloseMenu m;
	m.addSection( tr( "Set Origin" ) );
	QAction * aGTO = m.addAction( tr( "Geometry to Origin" ) );
	QAction * aOTG = m.addAction( tr( "Origin to Geometry" ) );
	QAction * aOTC = m.addAction( tr( "Origin to 3D Cursor" ) );
	QAction * r = m.exec( QCursor::pos() );
	if ( r == aGTO )
		setOrigin( 0 );
	else if ( r == aOTG )
		setOrigin( 1 );
	else if ( r == aOTC )
		setOrigin( 2 );
}

void GLView::setOrigin( int mode )
{
	// operate on the edited meshes in edit mode, the object selection otherwise
	const QSet<int> targets = editMode ? editShapeBlocks : objSelection;
	if ( !model || targets.isEmpty() )
		return;

	int done = 0;
	nifSnapshotOp( model, tr( "Set origin" ), [&]() {
		for ( int sb : targets ) {
			QModelIndex iBlock = model->getBlockIndex( sb );
			if ( !model->blockInherits( iBlock, "NiAVObject" )
				|| !model->getIndex( iBlock, "Translation" ).isValid() )
				continue;

			bool isShape = model->blockInherits( iBlock, "BSTriShape" );
			Node * node = scene->getNode( model, iBlock );
			Transform nw = node ? node->worldTrans() : Transform();
			float nws = ( nw.scale != 0.0f ) ? nw.scale : 1.0f;

			// geometry points in THIS node's local space (a plain NiNode
			// aggregates the vertices of its descendant shapes)
			QVector<Vector3> pts;
			if ( isShape ) {
				Shape * s = shapeForBlock( sb );
				if ( s )
					pts = s->verts;
			} else {
				Matrix nwrInv = nw.rotation.inverted();
				for ( Shape * s : scene->shapes ) {
					if ( !s || s->verts.isEmpty() )
						continue;
					int p = s->id();
					while ( p >= 0 && p != sb )
						p = model->getParent( p );
					if ( p != sb )
						continue;
					Transform swt = shapeRenderTrans( s );
					for ( const Vector3 & v : s->verts )
						pts.append( nwrInv * ( ( swt * v - nw.translation ) * ( 1.0f / nws ) ) );
				}
			}

			// centre C (node-local) that becomes the new origin
			Vector3 C;
			if ( mode == 2 ) {
				C = nw.rotation.inverted() * ( ( cursorPos - nw.translation ) * ( 1.0f / nws ) );
			} else {
				if ( pts.isEmpty() )
					continue;	// nothing to centre on
				Vector3 mn = pts.first(), mx = pts.first();
				for ( const Vector3 & v : pts )
					for ( int k = 0; k < 3; k++ ) {
						mn[k] = std::min( mn[k], v[k] );
						mx[k] = std::max( mx[k], v[k] );
					}
				C = ( mn + mx ) * 0.5f;
			}

			// shift the contents so C sits at the local origin: vertices for a
			// shape, the direct child translations for a plain NiNode
			if ( isShape ) {
				Shape * s = shapeForBlock( sb );
				int nv = s ? s->verts.size() : 0;
				for ( int i = 0; i < nv; i++ )
					tlSetVertexLocal( model, iBlock, i, s->verts[i] - C );
				tlUpdateBounds( model, iBlock );
			} else {
				QModelIndex iChildren = model->getIndex( iBlock, "Children" );
				for ( int cr = 0; cr < model->rowCount( iChildren ); cr++ ) {
					int cb = model->getLink( model->getIndex( iChildren, cr ) );
					if ( cb < 0 )
						continue;
					QModelIndex ic = model->getBlockIndex( cb );
					if ( !model->getIndex( ic, "Translation" ).isValid() )
						continue;
					model->set<Vector3>( ic, "Translation", model->get<Vector3>( ic, "Translation" ) - C );
				}
			}

			// Origin-to-X also moves the node so its contents stay put in world
			if ( mode != 0 ) {
				Vector3 Tl = model->get<Vector3>( iBlock, "Translation" );
				Matrix Rl = model->get<Matrix>( iBlock, "Rotation" );
				float Sl = model->get<float>( iBlock, "Scale" );
				model->set<Vector3>( iBlock, "Translation", Tl + Rl * ( C * Sl ) );
			}

			done++;
		}
	} );

	if ( done == 0 )
		emit gizmoStatus( tr( "Set Origin: nothing applicable selected" ) );
	else
		emit gizmoStatus( tr( "Set origin (%1 node%2)" ).arg( done ).arg( done == 1 ? "" : "s" ) );
	modelChanged();
}

bool GLView::isEditableMesh( const QModelIndex & iBlock ) const
{
	if ( !model || !iBlock.isValid() )
		return false;
	if ( model->blockInherits( iBlock, "NiParticleSystem" ) )
		return false;	// particle geometry is generated, not hand-editable
	return model->blockInherits( iBlock, "BSTriShape" )
	       || model->blockInherits( iBlock, "NiTriBasedGeom" )
	       || model->blockInherits( iBlock, "BSGeometry" );
}

void GLView::setEditMode( bool on )
{
	/* Physics Sim is exclusive with every other viewport mode, and the rule
	 * lives here rather than in the mode menu's handlers: two of the six
	 * already forgot it, which left the sim running underneath Pose Mode.
	 */
	if ( on && physicsPreview.active() )
		setPhysicsSimMode( false );
	if ( on == editMode )
		return;

	if ( knifeActive )
		cancelKnife();
	if ( loopCutActive )
		cancelLoopCut();

	if ( on ) {
		// walk up to the nearest editable mesh of the current selection
		int b = model ? model->getBlockNumber( QModelIndex( scene->currentBlock ) ) : -1;
		while ( b >= 0 && !isEditableMesh( model->getBlockIndex( b ) ) )
			b = model->getParent( b );
		if ( b < 0 ) {
			emit gizmoStatus( tr( "Edit Mode needs a mesh selected (BSTriShape / NiTriShape)" ) );
			return;
		}
		editMode = true;
		// Remember the global render preference, then let Edit Mode's explicit
		// cage preference decide whether it exposes evaluated or raw positions.
		// Weight Paint forces evaluated skinning immediately after entering.
		editSkinningWasEnabled = scene->hasOption( Scene::DoSkinning );
		scene->options.setFlag( Scene::DoSkinning, editDeformedCage );
		// edit every selected mesh (object-mode multi-selection), plus the one
		// the current block resolves to
		editShapeBlocks.clear();
		for ( int sb : objSelection ) {
			if ( isEditableMesh( model->getBlockIndex( sb ) ) )
				editShapeBlocks.insert( sb );
		}
		editShapeBlocks.insert( b );
		editShapeBlock = b;
		for ( int wb : editShapeBlocks )
			if ( Shape * shape = shapeForBlock( wb ) )
				shape->updateBoneTransforms();
		pickMode = 1;	// start in vertex select, like Blender
		// restore this session's remembered selection for these meshes,
		// re-deriving world positions from the current geometry (the mesh
		// or its transform may have changed since the selection was saved)
		pickedElems.clear();
		int typeBits = 0;
		for ( int wb : editShapeBlocks ) {
			auto it = savedElemSelections.constFind( wb );
			if ( it == savedElemSelections.constEnd() )
				continue;
			Shape * sp = shapeForBlock( wb );
			if ( !sp )
				continue;
			Transform wt = shapeRenderTrans( sp );
			int nv = sp->verts.size();
			for ( PickedElement pe : *it ) {
				if ( pe.type == 1 ) {
					if ( pe.e0 < 0 || pe.e0 >= nv )
						continue;
					pe.worldPos = wt * editVertexLocal( sp, pe.e0 );
					pe.wA = pe.worldPos;
				} else if ( pe.type == 2 ) {
					if ( pe.e0 < 0 || pe.e0 >= nv || pe.e1 < 0 || pe.e1 >= nv )
						continue;
					pe.wA = wt * editVertexLocal( sp, pe.e0 );
					pe.wB = wt * editVertexLocal( sp, pe.e1 );
					pe.wC = pe.wA;
					pe.worldPos = ( pe.wA + pe.wB ) / 2.0f;
				} else if ( pe.type == 3 ) {
					if ( pe.e0 < 0 || pe.e0 >= sp->triangles.size() )
						continue;
					const Triangle & tri = sp->triangles.at( pe.e0 );
					if ( tri[0] >= nv || tri[1] >= nv || tri[2] >= nv )
						continue;
					pe.wA = wt * editVertexLocal( sp, tri[0] );
					pe.wB = wt * editVertexLocal( sp, tri[1] );
					pe.wC = wt * editVertexLocal( sp, tri[2] );
					pe.worldPos = ( pe.wA + pe.wB + pe.wC ) * ( 1.0f / 3.0f );
				} else {
					continue;
				}
				typeBits |= ( pe.type == 3 ) ? 4 : pe.type;
				pickedElems.append( pe );
			}
		}
		if ( typeBits )
			pickMode = typeBits;	// re-enable the modes the restored elements need
		scene->editMode = true;
		scene->restPoseBlock = b;
		scene->transformDirty = true;	// rest-pose switch changes worldTrans derivation
		scene->hiddenTris = editHiddenTris;	// hidden elements apply in edit mode only
		emit gizmoStatus( tr( "Edit Mode (%1 mesh%2): 1/2/3 = vertex/edge/face, G/R/S, X delete, Shift+S snap, Tab exits" )
			.arg( editShapeBlocks.size() ).arg( editShapeBlocks.size() == 1 ? "" : "es" ) );
	} else {
		// remember the selection per mesh so re-entering edit mode on the
		// same object restores it (an empty save means "user deselected all")
		for ( int wb : editShapeBlocks ) {
			QVector<PickedElement> kept;
			for ( const PickedElement & pe : pickedElems )
				if ( pe.shapeBlock == wb )
					kept.append( pe );
			savedElemSelections.insert( wb, kept );
		}
		editMode = false;
		scene->options.setFlag( Scene::DoSkinning, editSkinningWasEnabled );
		editShapeBlock = -1;
		editShapeBlocks.clear();
		pickMode = 0;
		pickedElems.clear();
		if ( elemTransform )
			gizmoEndElement( false );
		scene->editMode = false;
		scene->restPoseBlock = -1;
		scene->transformDirty = true;	// rest-pose switch changes worldTrans derivation
		scene->hiddenTris.clear();	// object mode always shows the full mesh
		emit gizmoStatus( QString() );
	}

	emit editModeChanged( editMode );
	emit pickModeChanged( pickMode );
	doCompile = 1;	// rebuild so the rest-pose toggle takes effect
	update();
}

void GLView::objectSelectClick( int avBlock, bool shift )
{
	if ( editMode )
		return;
	recordSelection();
	if ( avBlock < 0 ) {
		if ( !shift ) {
			objSelection.clear();
			objActive = -1;
			emit objectSelectionChanged();
			update();
		}
		return;
	}

	if ( shift ) {
		// toggle; the toggled block becomes active if now selected
		if ( objSelection.contains( avBlock ) ) {
			objSelection.remove( avBlock );
			if ( objActive == avBlock )
				objActive = objSelection.isEmpty() ? -1 : *objSelection.constBegin();
		} else {
			objSelection.insert( avBlock );
			objActive = avBlock;
		}
	} else {
		objSelection.clear();
		objSelection.insert( avBlock );
		objActive = avBlock;
	}
	emit objectSelectionChanged();
	update();
}

void GLView::syncObjectSelection( int avBlock )
{
	// a plain single selection from the tree/list replaces the multi-selection.
	// If the block is already the active one (e.g. this is the echo of a viewport
	// multi-select click), keep the existing multi-selection intact.
	if ( editMode )
		return;
	// already part of the multi-selection: just make it active, keep the set
	if ( avBlock >= 0 && objSelection.contains( avBlock ) ) {
		if ( objActive != avBlock ) {
			objActive = avBlock;
			emit objectSelectionChanged();
			update();
		}
		return;
	}
	objSelection.clear();
	if ( avBlock >= 0 ) {
		objSelection.insert( avBlock );
		objActive = avBlock;
	} else {
		objActive = -1;
	}
	emit objectSelectionChanged();
	update();
}

void GLView::setObjectSelection( const QSet<int> & sel, int active )
{
	if ( editMode )
		return;
	objSelection = sel;
	objActive = ( active >= 0 && sel.contains( active ) ) ? active
	            : ( sel.isEmpty() ? -1 : *sel.constBegin() );
	emit objectSelectionChanged();
	update();
}

// ---- 2D triangle / rectangle overlap, for geometry-accurate box select ----
static bool tlSegSegHit( const QPointF & a, const QPointF & b, const QPointF & c, const QPointF & d )
{
	auto cross = []( const QPointF & p, const QPointF & q ) { return p.x() * q.y() - p.y() * q.x(); };
	QPointF r = b - a, s = d - c;
	double rxs = cross( r, s );
	if ( std::fabs( rxs ) < 1.0e-9 )
		return false;
	double t = cross( c - a, s ) / rxs;
	double u = cross( c - a, r ) / rxs;
	return t >= 0.0 && t <= 1.0 && u >= 0.0 && u <= 1.0;
}
static bool tlPointInTri2D( const QPointF & p, const QPointF & a, const QPointF & b, const QPointF & c )
{
	auto sign = []( const QPointF & p1, const QPointF & p2, const QPointF & p3 ) {
		return ( p1.x() - p3.x() ) * ( p2.y() - p3.y() ) - ( p2.x() - p3.x() ) * ( p1.y() - p3.y() );
	};
	double d1 = sign( p, a, b ), d2 = sign( p, b, c ), d3 = sign( p, c, a );
	bool neg = ( d1 < 0.0 ) || ( d2 < 0.0 ) || ( d3 < 0.0 );
	bool pos = ( d1 > 0.0 ) || ( d2 > 0.0 ) || ( d3 > 0.0 );
	return !( neg && pos );
}
//! Does the screen-space triangle (a,b,c) overlap the rectangle at all? Covers a
//! triangle vertex inside the box, the box sitting inside the triangle, and edge
//! crossings - so box select catches faces even when no vertex is in the box.
static bool tlBoxTriOverlap( const QRectF & r, const QPointF & a, const QPointF & b, const QPointF & c )
{
	if ( r.contains( a ) || r.contains( b ) || r.contains( c ) )
		return true;
	QPointF rc[4] = { r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft() };
	if ( tlPointInTri2D( rc[0], a, b, c ) )
		return true;
	QPointF tv[3] = { a, b, c };
	for ( int i = 0; i < 3; i++ )
		for ( int j = 0; j < 4; j++ )
			if ( tlSegSegHit( tv[i], tv[( i + 1 ) % 3], rc[j], rc[( j + 1 ) % 4] ) )
				return true;
	return false;
}

void GLView::beginBoxSelect()
{
	if ( !model )
		return;
	if ( riggingWeightPaintMode )
		setRiggingWeightPaintBrushEnabled( false );
	if ( vertexPaintMode )
		setVertexPaintBrushEnabled( false );
	if ( segmentPaintMode )
		setSegmentPaintBrushEnabled( false );
	boxSelecting = true;
	boxSelectDrag = false;
	boxSelectPrevActive = objActive;	// restored later if it survives the box
	setCursor( Qt::CrossCursor );
	emit gizmoStatus( tr( "Box select: drag a rectangle (Shift adds, Ctrl removes)" ) );
	update();
}

void GLView::applyBoxSelect( const QRect & rect, Qt::KeyboardModifiers mods )
{
	if ( !model || !scene )
		return;
	recordSelection();
	// plain drag adds, Shift- or Ctrl-drag deselects what's inside the box
	bool sub = mods & ( Qt::ShiftModifier | Qt::ControlModifier );
	bool xray = scene->xRay;
	QRect r = rect.normalized();

	// view direction into the scene, for back-face rejection when not x-raying
	Vector3 rayO, rayD;
	mouseRayWorld( QPointF( r.center() ), rayO, rayD );

	if ( !editMode ) {
		// object mode: a shape is picked if any of its geometry projects into the box.
		QSet<int> hit;
		QRectF rF( r );
		for ( Shape * s : scene->shapes ) {
			if ( !s || s->isHidden() )
				continue;
			Transform wt = shapeRenderTrans( s );
			int nv = s->verts.size();
			QVector<QPointF> sp( nv );
			QVector<bool> ok( nv, false );
			for ( int i = 0; i < nv; i++ ) {
				Vector3 local = scene->hasOption( Scene::DoSkinning )
					? s->skinVertex( i, s->verts.at( i ) ) : s->verts.at( i );
				ok[i] = worldToScreen( wt * local, sp[i] );
			}
			bool inside = false;
			// a vertex inside the box (fast path)
			for ( int i = 0; i < nv && !inside; i++ )
				if ( ok[i] && rF.contains( sp[i] ) )
					inside = true;
			// else the box may straddle an edge or sit inside a face: test the
			// actual triangles so any geometry under the box is caught
			if ( !inside ) {
				for ( const Triangle & t : s->triangles ) {
					if ( t[0] >= nv || t[1] >= nv || t[2] >= nv || !ok[t[0]] || !ok[t[1]] || !ok[t[2]] )
						continue;
					if ( tlBoxTriOverlap( rF, sp[t[0]], sp[t[1]], sp[t[2]] ) ) {
						inside = true;
						break;
					}
				}
			}
			// vertexless shapes: fall back to the node origin
			if ( !inside && nv == 0 ) {
				QPointF o;
				inside = worldToScreen( wt * Vector3(), o ) && rF.contains( o );
			}
			if ( inside )
				hit.insert( s->id() );
		}
		// additive by default: the box only ever grows the selection,
		// Shift/Ctrl-drag deselects; A / click-empty clears
		QSet<int> sel = sub ? ( objSelection - hit ) : ( objSelection | hit );
		// box select sets no new primary; keep the pre-box primary if it survived
		objSelection = sel;
		objActive = ( boxSelectPrevActive >= 0 && sel.contains( boxSelectPrevActive ) )
		            ? boxSelectPrevActive : -1;
		emit objectSelectionChanged();
		emit gizmoStatus( tr( "Box selected %1 object(s)" ).arg( sel.size() ) );
		if ( !boxReapplying ) {
			lastBoxRect = r;
			lastGestureKind = 1;
			emit boxSelectApplied();
		}
		update();
		return;
	}

	// edit mode: collect verts / edges / faces inside the box per pick mode
	QVector<PickedElement> box;
	for ( Shape * s : scene->shapes ) {
		if ( !s || s->isHidden() || !editShapeBlocks.contains( s->id() ) )
			continue;
		Transform wt = shapeRenderTrans( s );
		int nv = s->verts.size();
		QVector<Vector3> wv( nv );
		QVector<bool> inBox( nv, false );
		for ( int i = 0; i < nv; i++ ) {
			wv[i] = wt * editVertexLocal( s, i );
			QPointF p;
			if ( worldToScreen( wv[i], p ) )
				inBox[i] = r.contains( p.toPoint() );
		}
		// front-facing test (x-ray off = only what you can see): a triangle is
		// visible if its geometric normal faces the camera; a vertex/edge is
		// visible if it belongs to such a triangle
		QVector<bool> tFront( s->triangles.size(), true );
		QVector<bool> vFront;
		if ( !xray ) {
			vFront.fill( false, nv );
			for ( int t = 0; t < s->triangles.size(); t++ ) {
				const Triangle & tri = s->triangles.at( t );
				if ( tri[0] >= nv || tri[1] >= nv || tri[2] >= nv )
					continue;
				Vector3 n = Vector3::crossproduct( wv[tri[1]] - wv[tri[0]], wv[tri[2]] - wv[tri[0]] );
				bool front = Vector3::dotproduct( n, rayD ) < 0.0f;
				tFront[t] = front;
				if ( front ) {
					vFront[tri[0]] = true; vFront[tri[1]] = true; vFront[tri[2]] = true;
				}
			}
		}
		auto vVis = [&]( int i ) { return xray || ( i < vFront.size() && vFront[i] ); };

		if ( pickMode & 1 ) {
			for ( int i = 0; i < nv; i++ ) {
				if ( inBox[i] && vVis( i ) ) {
					PickedElement pe;
					pe.shapeBlock = s->id(); pe.type = 1; pe.e0 = i; pe.e1 = -1;
					pe.worldPos = wv[i]; pe.wA = pe.wB = pe.wC = wv[i];
					box.append( pe );
				}
			}
		}
		if ( pickMode & 2 ) {
			QSet<qint64> seen;
			for ( int t = 0; t < s->triangles.size(); t++ ) {
				const Triangle & tri = s->triangles.at( t );
				for ( int e = 0; e < 3; e++ ) {
					int a = tri[e], b = tri[( e + 1 ) % 3];
					if ( a >= nv || b >= nv )
						continue;
					int lo = std::min( a, b ), hi = std::max( a, b );
					qint64 key = ( qint64( lo ) << 32 ) | quint32( hi );
					if ( seen.contains( key ) )
						continue;
					seen.insert( key );
					if ( inBox[lo] && inBox[hi] && vVis( lo ) && vVis( hi ) ) {
						PickedElement pe;
						pe.shapeBlock = s->id(); pe.type = 2; pe.e0 = lo; pe.e1 = hi;
						pe.wA = wv[lo]; pe.wB = wv[hi]; pe.wC = pe.wA;
						pe.worldPos = ( wv[lo] + wv[hi] ) * 0.5f;
						box.append( pe );
					}
				}
			}
		}
		if ( pickMode & 4 ) {
			for ( int t = 0; t < s->triangles.size(); t++ ) {
				const Triangle & tri = s->triangles.at( t );
				if ( tri[0] >= nv || tri[1] >= nv || tri[2] >= nv )
					continue;
				if ( !xray && !tFront[t] )
					continue;
				Vector3 ctr = ( wv[tri[0]] + wv[tri[1]] + wv[tri[2]] ) / 3.0f;
				QPointF cp;
				if ( worldToScreen( ctr, cp ) && r.contains( cp.toPoint() ) ) {
					PickedElement pe;
					pe.shapeBlock = s->id(); pe.type = 3; pe.e0 = t; pe.e1 = -1;
					pe.wA = wv[tri[0]]; pe.wB = wv[tri[1]]; pe.wC = wv[tri[2]];
					pe.worldPos = ctr;
					Vector3 n = Vector3::crossproduct( pe.wB - pe.wA, pe.wC - pe.wA );
					n.normalize();
					pe.worldNormal = n;
					box.append( pe );
				}
			}
		}
	}

	// a marked quad selects / deselects as one face
	expandQuadPartners( box );

	// additive by default: plain drag adds, Shift/Ctrl-drag deselects
	for ( const PickedElement & pe : box ) {
		int at = pickedElems.indexOf( pe );
		if ( sub ) {
			if ( at >= 0 )
				pickedElems.remove( at );
		} else if ( at < 0 ) {
			pickedElems.append( pe );
		}
	}
	emit gizmoStatus( tr( "Box select: %1 element(s) selected" ).arg( pickedElems.size() ) );
	if ( !boxReapplying ) {
		lastBoxRect = r;
		lastGestureKind = 1;
		emit boxSelectApplied();
	}
	update();
}

void GLView::deselectLastGesture()
{
	// re-run the last box / circle stroke subtractively; only meaningful right
	// after the gesture (its coordinates are in screen space, so a camera move
	// retargets it)
	if ( lastGestureKind == 1 ) {
		if ( !lastBoxRect.isValid() || lastBoxRect.width() < 2 || lastBoxRect.height() < 2 )
			return;
		boxReapplying = true;
		applyBoxSelect( lastBoxRect, Qt::ControlModifier );
		boxReapplying = false;
	} else if ( lastGestureKind == 2 && !lastCircleStroke.isEmpty() ) {
		recordSelection();
		float saved = circleSelectRadius;
		circleSelectRadius = lastCircleStrokeRad;
		for ( const QPointF & p : lastCircleStroke )
			applyCircleSelect( p, true );
		circleSelectRadius = saved;
	}
}

void GLView::selectAll( int action )
{
	// action: 0 = toggle like Blender's A key (all if nothing picked, else
	// deselect), 1 = select all, 2 = deselect all
	if ( !model )
		return;
	/* lane NIGHTHAZE1: select all in a cell view (thousands of refs, A key, Select > All, every caller) froze the
	 * window: refused there, deselect kept; a plain NIF view selects all as before */
	if ( action != 2 && cellCamBoundsIsCell( model ) ) {
		const bool clears = action == 0 && ( editMode ? !pickedElems.isEmpty() : !objSelection.isEmpty() );
		if ( !clears ) {
			std::fprintf( stderr, "select all: refused in the cell view (%d shapes; deselect still works)\n",
				scene ? int( scene->shapes.size() ) : 0 );
			return;
		}
	}
	if ( riggingWeightPaintMode )
		setRiggingWeightPaintBrushEnabled( false );
	if ( vertexPaintMode )
		setVertexPaintBrushEnabled( false );
	if ( segmentPaintMode )
		setSegmentPaintBrushEnabled( false );
	recordSelection();
	if ( editMode ) {
		bool clearOnly = ( action == 2 ) || ( action == 0 && !pickedElems.isEmpty() );
		pickedElems.clear();
		if ( !clearOnly ) {
			for ( int wb : editShapeBlocks ) {
				Shape * sp = shapeForBlock( wb );
				if ( !sp )
					continue;
				Transform wt = shapeRenderTrans( sp );
				int nv = sp->verts.size();
				if ( pickMode & 4 ) {
					for ( int t = 0; t < sp->triangles.size(); t++ ) {
						const Triangle & tri = sp->triangles.at( t );
						if ( tri[0] >= nv || tri[1] >= nv || tri[2] >= nv )
							continue;
						PickedElement pe;
						pe.shapeBlock = wb;
						pe.type = 3;
						pe.e0 = t;
						pe.wA = wt * editVertexLocal( sp, tri[0] );
						pe.wB = wt * editVertexLocal( sp, tri[1] );
						pe.wC = wt * editVertexLocal( sp, tri[2] );
						pe.worldPos = ( pe.wA + pe.wB + pe.wC ) * ( 1.0f / 3.0f );
						pickedElems.append( pe );
					}
				} else if ( pickMode & 2 ) {
					// edge mode: every unique non-degenerate edge
					QSet<quint64> seen;
					for ( int t = 0; t < sp->triangles.size(); t++ ) {
						const Triangle & tri = sp->triangles.at( t );
						if ( tri[0] >= nv || tri[1] >= nv || tri[2] >= nv
							|| tri[0] == tri[1] || tri[1] == tri[2] || tri[0] == tri[2] )
							continue;
						for ( int e = 0; e < 3; e++ ) {
							const int a = tri[e], b = tri[( e + 1 ) % 3];
							const quint64 k = ( quint64( quint32( std::min( a, b ) ) ) << 32 )
								| quint32( std::max( a, b ) );
							if ( seen.contains( k ) )
								continue;
							seen.insert( k );
							PickedElement pe;
							pe.shapeBlock = wb;
							pe.type = 2;
							pe.e0 = a;
							pe.e1 = b;
							pe.wA = wt * editVertexLocal( sp, a );
							pe.wB = wt * editVertexLocal( sp, b );
							pe.worldPos = ( pe.wA + pe.wB ) * 0.5f;
							pickedElems.append( pe );
						}
					}
				} else {
					for ( int vi = 0; vi < nv; vi++ ) {
						PickedElement pe;
						pe.shapeBlock = wb;
						pe.type = 1;
						pe.e0 = vi;
						pe.worldPos = wt * editVertexLocal( sp, vi );
						pe.wA = pe.worldPos;
						pickedElems.append( pe );
					}
				}
			}
		}
		update();
	} else {
		bool clearOnly = ( action == 2 ) || ( action == 0 && !objSelection.isEmpty() );
		objSelection.clear();
		objActive = -1;
		if ( !clearOnly ) {
			for ( Shape * sp : scene->shapes ) {
				if ( sp && !sp->isHidden() ) {
					objSelection.insert( sp->id() );
					objActive = sp->id();
				}
			}
		}
		emit objectSelectionChanged();
		update();
	}
}

void GLView::selectMoreLess( bool more )
{
	// Blender Ctrl+= / Ctrl+-: grow the selection one adjacency ring, or drop
	// its boundary elements
	if ( !editMode || !model || pickedElems.isEmpty() )
		return;
	if ( riggingWeightPaintMode )
		setRiggingWeightPaintBrushEnabled( false );
	if ( vertexPaintMode )
		setVertexPaintBrushEnabled( false );
	if ( segmentPaintMode )
		setSegmentPaintBrushEnabled( false );
	recordSelection();

	auto ekey = []( int a, int b ) {
		return ( qint64( std::min( a, b ) ) << 32 ) | quint32( std::max( a, b ) );
	};

	QVector<PickedElement> result;
	for ( int wb : editShapeBlocks ) {
		Shape * sp = shapeForBlock( wb );
		if ( !sp )
			continue;
		Transform wt = shapeRenderTrans( sp );
		int nv = sp->verts.size();

		QSet<int> selV, selF;
		QSet<qint64> selE;
		for ( const PickedElement & pe : pickedElems ) {
			if ( pe.shapeBlock != wb )
				continue;
			if ( pe.type == 1 )
				selV.insert( pe.e0 );
			else if ( pe.type == 2 )
				selE.insert( ekey( pe.e0, pe.e1 ) );
			else if ( pe.type == 3 )
				selF.insert( pe.e0 );
		}
		if ( selV.isEmpty() && selE.isEmpty() && selF.isEmpty() )
			continue;

		// adjacency from the triangle list
		QHash<int, QSet<int>> vAdj;
		QHash<qint64, QVector<int>> eTris;
		for ( int t = 0; t < sp->triangles.size(); t++ ) {
			const Triangle & tri = sp->triangles.at( t );
			if ( tri[0] >= nv || tri[1] >= nv || tri[2] >= nv )
				continue;
			for ( int e = 0; e < 3; e++ ) {
				int a = tri[e], b = tri[( e + 1 ) % 3];
				vAdj[a].insert( b );
				vAdj[b].insert( a );
				eTris[ ekey( a, b ) ].append( t );
			}
		}

		QSet<int> newV = selV, newF = selF;
		QSet<qint64> newE = selE;

		if ( more ) {
			for ( int v : selV )
				for ( int n : vAdj.value( v ) )
					newV.insert( n );
			// edges grow across shared endpoints
			QSet<int> evs;
			for ( qint64 k : selE ) {
				evs.insert( int( k >> 32 ) );
				evs.insert( int( k & 0xffffffff ) );
			}
			for ( auto it = eTris.constBegin(); it != eTris.constEnd(); ++it ) {
				int a = int( it.key() >> 32 ), b = int( it.key() & 0xffffffff );
				if ( evs.contains( a ) || evs.contains( b ) )
					newE.insert( it.key() );
			}
			// faces grow across shared edges
			for ( int t : selF ) {
				const Triangle & tri = sp->triangles.at( t );
				for ( int e = 0; e < 3; e++ )
					for ( int n : eTris.value( ekey( tri[e], tri[( e + 1 ) % 3] ) ) )
						newF.insert( n );
			}
		} else {
			// keep only elements whose whole neighborhood is selected
			newV.clear();
			newE.clear();
			newF.clear();
			for ( int v : selV ) {
				bool inner = true;
				for ( int n : vAdj.value( v ) ) {
					if ( !selV.contains( n ) ) {
						inner = false;
						break;
					}
				}
				if ( inner )
					newV.insert( v );
			}
			for ( qint64 k : selE ) {
				int ends[2] = { int( k >> 32 ), int( k & 0xffffffff ) };
				bool inner = true;
				for ( int end : ends ) {
					for ( int n : vAdj.value( end ) ) {
						if ( !selE.contains( ekey( end, n ) ) ) {
							inner = false;
							break;
						}
					}
					if ( !inner )
						break;
				}
				if ( inner )
					newE.insert( k );
			}
			for ( int t : selF ) {
				const Triangle & tri = sp->triangles.at( t );
				bool inner = true;
				for ( int e = 0; e < 3 && inner; e++ ) {
					for ( int n : eTris.value( ekey( tri[e], tri[( e + 1 ) % 3] ) ) ) {
						if ( n != t && !selF.contains( n ) ) {
							inner = false;
							break;
						}
					}
				}
				if ( inner )
					newF.insert( t );
			}
		}

		// rebuild the picks with fresh world coordinates
		for ( int v : newV ) {
			if ( v < 0 || v >= nv )
				continue;
			PickedElement pe;
			pe.shapeBlock = wb;
			pe.type = 1;
			pe.e0 = v;
			pe.e1 = -1;
			pe.worldPos = wt * editVertexLocal( sp, v );
			pe.wA = pe.wB = pe.wC = pe.worldPos;
			result.append( pe );
		}
		for ( qint64 k : newE ) {
			int a = int( k >> 32 ), b = int( k & 0xffffffff );
			if ( a < 0 || a >= nv || b < 0 || b >= nv )
				continue;
			PickedElement pe;
			pe.shapeBlock = wb;
			pe.type = 2;
			pe.e0 = a;
			pe.e1 = b;
			pe.wA = wt * editVertexLocal( sp, a );
			pe.wB = wt * editVertexLocal( sp, b );
			pe.wC = pe.wA;
			pe.worldPos = ( pe.wA + pe.wB ) / 2.0f;
			result.append( pe );
		}
		for ( int t : newF ) {
			if ( t < 0 || t >= sp->triangles.size() )
				continue;
			const Triangle & tri = sp->triangles.at( t );
			if ( tri[0] >= nv || tri[1] >= nv || tri[2] >= nv )
				continue;
			PickedElement pe;
			pe.shapeBlock = wb;
			pe.type = 3;
			pe.e0 = t;
			pe.e1 = -1;
			pe.wA = wt * editVertexLocal( sp, tri[0] );
			pe.wB = wt * editVertexLocal( sp, tri[1] );
			pe.wC = wt * editVertexLocal( sp, tri[2] );
			pe.worldPos = ( pe.wA + pe.wB + pe.wC ) * ( 1.0f / 3.0f );
			Vector3 n = Vector3::crossproduct( pe.wB - pe.wA, pe.wC - pe.wA );
			n.normalize();
			pe.worldNormal = n;
			result.append( pe );
		}
	}

	pickedElems = result;
	emit gizmoStatus( ( more ? tr( "Select More: %1 element(s)" ) : tr( "Select Less: %1 element(s)" ) )
		.arg( pickedElems.size() ) );
	update();
}

bool GLView::selectEdgeLoop( const QPointF & pos, bool extend )
{
	if ( !editMode || !model )
		return false;

	// need an edge under the cursor whatever the current pick mode is
	int savedMode = pickMode;
	pickMode = 2;
	PickedElement hit;
	bool ok = pickElementUnder( pos, hit );
	pickMode = savedMode;
	if ( !ok || hit.type != 2 )
		return false;

	Shape * sp = shapeForBlock( hit.shapeBlock );
	if ( !sp )
		return false;
	int nv = sp->verts.size();

	auto ekey = []( int a, int b ) {
		return ( qint64( std::min( a, b ) ) << 32 ) | quint32( std::max( a, b ) );
	};

	QHash<qint64, QVector<int>> eTris;
	QHash<int, QVector<QPair<int, qint64>>> vEdges;	// vert -> (other end, edge key)
	for ( int t = 0; t < sp->triangles.size(); t++ ) {
		const Triangle & tri = sp->triangles.at( t );
		if ( tri[0] >= nv || tri[1] >= nv || tri[2] >= nv )
			continue;
		for ( int e = 0; e < 3; e++ ) {
			int a = tri[e], b = tri[( e + 1 ) % 3];
			qint64 k = ekey( a, b );
			if ( !eTris.contains( k ) ) {
				vEdges[a].append( qMakePair( b, k ) );
				vEdges[b].append( qMakePair( a, k ) );
			}
			eTris[k].append( t );
		}
	}

	auto edgeDir = [this, sp]( int from, int to ) {
		Vector3 d = editVertexLocal( sp, to ) - editVertexLocal( sp, from );
		float l = d.length();
		if ( l > 1.0e-8f )
			d /= l;
		return d;
	};

	// walk from both ends of the clicked edge. A triangulated mesh has no true
	// quad loops, so continue with the most collinear edge that shares no
	// triangle with the current one (boundary edges walk the boundary instead)
	QSet<qint64> loop;
	qint64 startKey = ekey( hit.e0, hit.e1 );
	loop.insert( startKey );
	for ( int dir = 0; dir < 2; dir++ ) {
		int prev = ( dir == 0 ) ? hit.e0 : hit.e1;
		int cur = ( dir == 0 ) ? hit.e1 : hit.e0;
		qint64 curKey = startKey;
		for ( int guard = 0; guard < 100000; guard++ ) {
			bool curBoundary = eTris.value( curKey ).size() < 2;
			Vector3 inDir = edgeDir( prev, cur );
			int bestNext = -1;
			qint64 bestKey = 0;
			float bestDot = 0.5f;	// require the turn to stay under ~60 degrees
			for ( const auto & cand : vEdges.value( cur ) ) {
				if ( cand.second == curKey || loop.contains( cand.second ) )
					continue;
				bool candBoundary = eTris.value( cand.second ).size() < 2;
				if ( curBoundary ) {
					if ( !candBoundary )
						continue;	// a boundary loop stays on the boundary
				} else {
					bool shares = false;
					for ( int t : eTris.value( curKey ) ) {
						if ( eTris.value( cand.second ).contains( t ) ) {
							shares = true;
							break;
						}
					}
					if ( shares )
						continue;
				}
				float dot = Vector3::dotproduct( inDir, edgeDir( cur, cand.first ) );
				if ( dot > bestDot ) {
					bestDot = dot;
					bestNext = cand.first;
					bestKey = cand.second;
				}
			}
			if ( bestNext < 0 )
				break;
			loop.insert( bestKey );
			prev = cur;
			cur = bestNext;
			curKey = bestKey;
		}
	}

	recordSelection();
	if ( !extend )
		pickedElems.clear();
	Transform wt = shapeRenderTrans( sp );
	for ( qint64 k : loop ) {
		int a = int( k >> 32 ), b = int( k & 0xffffffff );
		if ( a < 0 || a >= nv || b < 0 || b >= nv )
			continue;
		PickedElement pe;
		pe.shapeBlock = hit.shapeBlock;
		pe.type = 2;
		pe.e0 = a;
		pe.e1 = b;
		pe.wA = wt * editVertexLocal( sp, a );
		pe.wB = wt * editVertexLocal( sp, b );
		pe.wC = pe.wA;
		pe.worldPos = ( pe.wA + pe.wB ) / 2.0f;
		if ( pickedElems.indexOf( pe ) < 0 )
			pickedElems.append( pe );
	}
	if ( !( pickMode & 2 ) )
		setPickMode( pickMode | 2 );	// make the loop visible and editable
	emit gizmoStatus( tr( "Edge loop: %1 edge(s)" ).arg( loop.size() ) );
	update();
	return true;
}

float GLView::circleSelectRadius = 26.0f;

void GLView::beginCircleSelect()
{
	if ( !model )
		return;
	if ( riggingWeightPaintMode )
		setRiggingWeightPaintBrushEnabled( false );
	if ( vertexPaintMode )
		setVertexPaintBrushEnabled( false );
	if ( segmentPaintMode )
		setSegmentPaintBrushEnabled( false );
	boxSelecting = false;	// the two gadgets are exclusive
	boxSelectDrag = false;
	circleSelecting = true;
	circlePainting = false;
	circleErasing = false;
	circleSelectPos = QPointF( mapFromGlobal( QCursor::pos() ) );
	setCursor( Qt::BlankCursor );
	emit gizmoStatus( tr( "Circle Select:  LMB paint select, MMB deselect, wheel = size, RMB/Esc = done" ) );
	update();
}

void GLView::applyRiggingWeightPaintBrush( const QPointF & from, const QPointF & to )
{
	if ( !riggingWeightPaintMode || !riggingWeightPaintBrushEnabled || !model || !scene )
		return;
	Shape * shape = shapeForBlock( riggingWeightPaintTarget );
	if ( !shape || shape->isHidden() || shape->verts.isEmpty() )
		return;

	int nv = shape->verts.size();
	if ( !riggingWeightPaintProjectionValid ) {
		Transform wt = shapeRenderTrans( shape );
		QVector<Vector3> world( nv );
		for ( int vertex = 0; vertex < nv; vertex++ )
			world[vertex] = wt * editVertexLocal( shape, vertex );

		QVector<bool> front;
		if ( !scene->xRay ) {
			front.fill( false, nv );
			Vector3 rayOrigin, rayDirection;
			mouseRayWorld( to, rayOrigin, rayDirection );
			for ( const Triangle & triangle : shape->triangles ) {
				if ( triangle[0] >= nv || triangle[1] >= nv || triangle[2] >= nv )
					continue;
				Vector3 normal = Vector3::crossproduct( world[triangle[1]] - world[triangle[0]],
					world[triangle[2]] - world[triangle[0]] );
				if ( Vector3::dotproduct( normal, rayDirection ) < 0.0f ) {
					front[triangle[0]] = true;
					front[triangle[1]] = true;
					front[triangle[2]] = true;
				}
			}
		}

		riggingWeightPaintScreen.resize( nv );
		riggingWeightPaintCandidates.clear();
		QSet<int> selected = pickedVertexRefs().value( riggingWeightPaintTarget );
		auto cacheVertex = [&]( int vertex ) {
			if ( vertex < 0 || vertex >= nv || ( !scene->xRay && !front.value( vertex ) ) )
				return;
			QPointF screen;
			if ( worldToScreen( world.at( vertex ), screen ) ) {
				riggingWeightPaintScreen[vertex] = screen;
				riggingWeightPaintCandidates.append( vertex );
			}
		};
		if ( selected.isEmpty() ) {
			riggingWeightPaintCandidates.reserve( nv );
			for ( int vertex = 0; vertex < nv; vertex++ )
				cacheVertex( vertex );
		} else {
			riggingWeightPaintCandidates.reserve( selected.size() );
			for ( int vertex : selected )
				cacheVertex( vertex );
		}
		riggingWeightPaintProjectionValid = true;
	}

	QVector<int> vertices;
	QVector<float> falloff;
	float radius2 = riggingWeightPaintRadius * riggingWeightPaintRadius;
	QPointF segment = to - from;
	qreal segmentLength2 = segment.x() * segment.x() + segment.y() * segment.y();
	vertices.reserve( riggingWeightPaintCandidates.size() );
	falloff.reserve( riggingWeightPaintCandidates.size() );
	auto testVertex = [&]( int vertex ) {
		const QPointF & screen = riggingWeightPaintScreen.at( vertex );
		qreal t = 0.0;
		if ( segmentLength2 > 1.0e-6 ) {
			QPointF fromVertex = screen - from;
			t = qBound( qreal( 0.0 ),
				( fromVertex.x() * segment.x() + fromVertex.y() * segment.y() ) / segmentLength2,
				qreal( 1.0 ) );
		}
		QPointF delta = screen - ( from + segment * t );
		float distance2 = float( delta.x() * delta.x() + delta.y() * delta.y() );
		if ( distance2 > radius2 )
			return;
		float linear = 1.0f - std::sqrt( distance2 ) / riggingWeightPaintRadius;
		float smooth = linear * linear * ( 3.0f - 2.0f * linear );
		vertices.append( vertex );
		falloff.append( smooth );
	};
	for ( int vertex : riggingWeightPaintCandidates )
		testVertex( vertex );
	if ( vertices.isEmpty() )
		return;
	emit riggingWeightBrushSample( riggingWeightPaintTarget, vertices, falloff,
		riggingWeightPaintBrushMode, riggingWeightPaintWeight, riggingWeightPaintStrength );

	// X-mirror: the position-paired partners of the brushed verts form the
	// mirrored half of the stroke (partners already under the brush are
	// skipped — they were painted directly)
	if ( riggingPaintMirrorX ) {
		QSet<int> brushed( vertices.constBegin(), vertices.constEnd() );
		QVector<int> mVerts;
		QVector<float> mFall;
		mVerts.reserve( vertices.size() );
		mFall.reserve( vertices.size() );
		for ( int i = 0; i < vertices.size(); i++ ) {
			const int mi = mirrorPartnerOf( riggingWeightPaintTarget, vertices.at( i ) );
			if ( mi >= 0 && !brushed.contains( mi ) ) {
				mVerts.append( mi );
				mFall.append( falloff.at( i ) );
			}
		}
		if ( !mVerts.isEmpty() )
			emit riggingWeightBrushSampleMirrored( riggingWeightPaintTarget, mVerts, mFall,
				riggingWeightPaintBrushMode, riggingWeightPaintWeight, riggingWeightPaintStrength );
	}
}

void GLView::applyVertexPaintBrush( const QPointF & from, const QPointF & to )
{
	if ( !vertexPaintMode || !vertexPaintBrushEnabled || !model || !scene )
		return;
	Shape * shape = shapeForBlock( vertexPaintTarget );
	if ( !shape || shape->isHidden() || shape->verts.isEmpty() )
		return;

	const int nv = shape->verts.size();
	if ( !vertexPaintProjectionValid ) {
		Transform wt = shapeRenderTrans( shape );
		QVector<Vector3> world( nv );
		for ( int vertex = 0; vertex < nv; vertex++ )
			world[vertex] = wt * editVertexLocal( shape, vertex );

		QVector<bool> front;
		if ( !scene->xRay ) {
			front.fill( false, nv );
			Vector3 rayOrigin, rayDirection;
			mouseRayWorld( to, rayOrigin, rayDirection );
			for ( const Triangle & triangle : shape->triangles ) {
				if ( triangle[0] >= nv || triangle[1] >= nv || triangle[2] >= nv )
					continue;
				Vector3 normal = Vector3::crossproduct( world[triangle[1]] - world[triangle[0]],
					world[triangle[2]] - world[triangle[0]] );
				if ( Vector3::dotproduct( normal, rayDirection ) < 0.0f ) {
					front[triangle[0]] = true;
					front[triangle[1]] = true;
					front[triangle[2]] = true;
				}
			}
		}

		vertexPaintScreen.resize( nv );
		vertexPaintCandidates.clear();
		QSet<int> selected = pickedVertexRefs().value( vertexPaintTarget );
		auto cacheVertex = [&]( int vertex ) {
			if ( vertex < 0 || vertex >= nv || ( !scene->xRay && !front.value( vertex ) ) )
				return;
			QPointF screen;
			if ( worldToScreen( world.at( vertex ), screen ) ) {
				vertexPaintScreen[vertex] = screen;
				vertexPaintCandidates.append( vertex );
			}
		};
		if ( selected.isEmpty() ) {
			vertexPaintCandidates.reserve( nv );
			for ( int vertex = 0; vertex < nv; vertex++ )
				cacheVertex( vertex );
		} else {
			vertexPaintCandidates.reserve( selected.size() );
			for ( int vertex : selected )
				cacheVertex( vertex );
		}
		vertexPaintProjectionValid = true;
	}

	QVector<int> vertices;
	QVector<float> falloff;
	const float radius2 = vertexPaintRadius * vertexPaintRadius;
	QPointF segment = to - from;
	qreal segmentLength2 = segment.x() * segment.x() + segment.y() * segment.y();
	vertices.reserve( vertexPaintCandidates.size() );
	falloff.reserve( vertexPaintCandidates.size() );
	for ( int vertex : vertexPaintCandidates ) {
		const QPointF & screen = vertexPaintScreen.at( vertex );
		qreal t = 0.0;
		if ( segmentLength2 > 1.0e-6 ) {
			QPointF fromVertex = screen - from;
			t = qBound( qreal( 0.0 ),
				( fromVertex.x() * segment.x() + fromVertex.y() * segment.y() ) / segmentLength2,
				qreal( 1.0 ) );
		}
		QPointF delta = screen - ( from + segment * t );
		float distance2 = float( delta.x() * delta.x() + delta.y() * delta.y() );
		if ( distance2 > radius2 )
			continue;
		float linear = 1.0f - std::sqrt( distance2 ) / vertexPaintRadius;
		float smooth = linear * linear * ( 3.0f - 2.0f * linear );
		vertices.append( vertex );
		falloff.append( smooth );
	}
	if ( !vertices.isEmpty() )
		emit vertexPaintBrushSample( vertexPaintTarget, vertices, falloff );
}

void GLView::applySegmentPaintBrush( const QPointF & from, const QPointF & to )
{
	if ( !segmentPaintMode || !segmentPaintBrushEnabled || !model || !scene ) return;
	Shape * shape = shapeForBlock( segmentPaintTarget );
	if ( !shape || shape->isHidden() || shape->triangles.isEmpty() ) return;
	const int nt = shape->triangles.size();
	const int nv = shape->verts.size();
	if ( !segmentPaintProjectionValid ) {
		Transform wt = shapeRenderTrans( shape );
		QVector<Vector3> world( nv );
		for ( int vertex = 0; vertex < nv; vertex++ )
			world[vertex] = wt * editVertexLocal( shape, vertex );
		QSet<int> selectedFaces;
		for ( const PickedElement & pe : pickedElems )
			if ( pe.shapeBlock == segmentPaintTarget && pe.type == 3 && pe.e0 >= 0 )
				selectedFaces.insert( pe.e0 );
		const bool masked = !pickedElems.isEmpty();
		QSet<int> selectedVertices;
		if ( masked && selectedFaces.isEmpty() )
			selectedVertices = pickedVertexRefs().value( segmentPaintTarget );
		segmentPaintScreen.resize( nt );
		segmentPaintCandidates.clear();
		Vector3 rayOrigin, rayDirection;
		mouseRayWorld( to, rayOrigin, rayDirection );
		for ( int triangleIndex = 0; triangleIndex < nt; triangleIndex++ ) {
			const Triangle & triangle = shape->triangles.at( triangleIndex );
			if ( triangle[0] >= nv || triangle[1] >= nv || triangle[2] >= nv ) continue;
			if ( masked ) {
				if ( !selectedFaces.isEmpty() && !selectedFaces.contains( triangleIndex ) ) continue;
				if ( selectedFaces.isEmpty() && !selectedVertices.contains( triangle[0] )
					&& !selectedVertices.contains( triangle[1] )
					&& !selectedVertices.contains( triangle[2] ) ) continue;
			}
			Vector3 normal = Vector3::crossproduct( world[triangle[1]] - world[triangle[0]],
				world[triangle[2]] - world[triangle[0]] );
			if ( !scene->xRay && Vector3::dotproduct( normal, rayDirection ) >= 0.0f ) continue;
			QPointF screen;
			if ( worldToScreen( ( world[triangle[0]] + world[triangle[1]] + world[triangle[2]] ) / 3.0f, screen ) ) {
				segmentPaintScreen[triangleIndex] = screen;
				segmentPaintCandidates.append( triangleIndex );
			}
		}
		segmentPaintProjectionValid = true;
	}
	QVector<int> triangles;
	const float radius2 = segmentPaintRadius * segmentPaintRadius;
	QPointF segment = to - from;
	qreal length2 = segment.x() * segment.x() + segment.y() * segment.y();
	for ( int triangleIndex : segmentPaintCandidates ) {
		const QPointF & screen = segmentPaintScreen.at( triangleIndex );
		qreal t = 0.0;
		if ( length2 > 1.0e-6 ) {
			QPointF d = screen - from;
			t = qBound( qreal( 0.0 ),
				( d.x() * segment.x() + d.y() * segment.y() ) / length2, qreal( 1.0 ) );
		}
		QPointF delta = screen - ( from + segment * t );
		if ( float( delta.x() * delta.x() + delta.y() * delta.y() ) <= radius2 )
			triangles.append( triangleIndex );
	}
	if ( !triangles.isEmpty() )
		emit segmentPaintBrushSample( segmentPaintTarget, triangles );
}

void GLView::applyCircleSelect( const QPointF & pos, bool erase )
{
	if ( !model || !scene )
		return;
	float rad = circleSelectRadius;
	float rad2 = rad * rad;
	auto inCircleF = [&]( const QPointF & p ) {
		QPointF d = p - pos;
		return float( d.x() * d.x() + d.y() * d.y() ) <= rad2;
	};

	// view direction for back-face rejection when not x-raying
	Vector3 rayO, rayD;
	mouseRayWorld( pos, rayO, rayD );
	bool xray = scene->xRay;

	if ( !editMode ) {
		// object mode: any vertex under the brush picks the shape
		for ( Shape * s : scene->shapes ) {
			if ( !s || s->isHidden() )
				continue;
			Transform wt = shapeRenderTrans( s );
			bool inside = false;
			QPointF sp2;
			for ( const Vector3 & v : s->verts ) {
				if ( worldToScreen( wt * v, sp2 ) && inCircleF( sp2 ) ) {
					inside = true;
					break;
				}
			}
			if ( !inside && s->verts.isEmpty() )
				inside = worldToScreen( wt * Vector3(), sp2 ) && inCircleF( sp2 );
			if ( !inside )
				continue;
			if ( erase ) {
				objSelection.remove( s->id() );
				if ( objActive == s->id() )
					objActive = objSelection.isEmpty() ? -1 : *objSelection.constBegin();
			} else {
				objSelection.insert( s->id() );
			}
		}
		emit objectSelectionChanged();
		update();
		return;
	}

	// edit mode: verts / edges / faces under the brush per pick mode
	for ( Shape * s : scene->shapes ) {
		if ( !s || s->isHidden() || !editShapeBlocks.contains( s->id() ) )
			continue;
		Transform wt = shapeRenderTrans( s );
		int nv = s->verts.size();
		QVector<Vector3> wv( nv );
		QVector<QPointF> sp( nv );
		QVector<bool> in( nv, false ), ok( nv, false );
		for ( int i = 0; i < nv; i++ ) {
			wv[i] = wt * editVertexLocal( s, i );
			ok[i] = worldToScreen( wv[i], sp[i] );
			in[i] = ok[i] && inCircleF( sp[i] );
		}
		// front-facing test, same rule as box select
		QVector<bool> tFront( s->triangles.size(), true );
		QVector<bool> vFront;
		if ( !xray ) {
			vFront.fill( false, nv );
			for ( int t = 0; t < s->triangles.size(); t++ ) {
				const Triangle & tri = s->triangles.at( t );
				if ( tri[0] >= nv || tri[1] >= nv || tri[2] >= nv )
					continue;
				Vector3 n = Vector3::crossproduct( wv[tri[1]] - wv[tri[0]], wv[tri[2]] - wv[tri[0]] );
				bool front = Vector3::dotproduct( n, rayD ) < 0.0f;
				tFront[t] = front;
				if ( front ) {
					vFront[tri[0]] = true;
					vFront[tri[1]] = true;
					vFront[tri[2]] = true;
				}
			}
		}
		auto vVis = [&]( int i ) { return xray || ( i < vFront.size() && vFront[i] ); };
		auto applyPick = [&]( PickedElement & pe ) {
			int at = pickedElems.indexOf( pe );
			if ( erase ) {
				if ( at >= 0 )
					pickedElems.remove( at );
			} else if ( at < 0 ) {
				pickedElems.append( pe );
			}
		};

		if ( pickMode & 1 ) {
			for ( int i = 0; i < nv; i++ ) {
				if ( in[i] && vVis( i ) ) {
					PickedElement pe;
					pe.shapeBlock = s->id();
					pe.type = 1;
					pe.e0 = i;
					pe.e1 = -1;
					pe.worldPos = wv[i];
					pe.wA = pe.wB = pe.wC = wv[i];
					applyPick( pe );
				}
			}
		}
		if ( pickMode & 2 ) {
			QSet<qint64> seen;
			for ( int t = 0; t < s->triangles.size(); t++ ) {
				const Triangle & tri = s->triangles.at( t );
				for ( int e = 0; e < 3; e++ ) {
					int a = tri[e], b = tri[( e + 1 ) % 3];
					if ( a >= nv || b >= nv )
						continue;
					int lo = std::min( a, b ), hi = std::max( a, b );
					qint64 key = ( qint64( lo ) << 32 ) | quint32( hi );
					if ( seen.contains( key ) )
						continue;
					seen.insert( key );
					// the brush touches an edge if either endpoint or the
					// midpoint falls inside the circle
					bool touch = ( in[lo] && vVis( lo ) ) || ( in[hi] && vVis( hi ) );
					if ( !touch && ok[lo] && ok[hi] && vVis( lo ) && vVis( hi ) )
						touch = inCircleF( ( sp[lo] + sp[hi] ) / 2.0 );
					if ( touch ) {
						PickedElement pe;
						pe.shapeBlock = s->id();
						pe.type = 2;
						pe.e0 = lo;
						pe.e1 = hi;
						pe.wA = wv[lo];
						pe.wB = wv[hi];
						pe.wC = pe.wA;
						pe.worldPos = ( wv[lo] + wv[hi] ) * 0.5f;
						applyPick( pe );
					}
				}
			}
		}
		if ( pickMode & 4 ) {
			for ( int t = 0; t < s->triangles.size(); t++ ) {
				const Triangle & tri = s->triangles.at( t );
				if ( tri[0] >= nv || tri[1] >= nv || tri[2] >= nv )
					continue;
				if ( !xray && !tFront[t] )
					continue;
				Vector3 ctr = ( wv[tri[0]] + wv[tri[1]] + wv[tri[2]] ) / 3.0f;
				QPointF cp;
				bool touch = worldToScreen( ctr, cp ) && inCircleF( cp );
				for ( int e = 0; e < 3 && !touch; e++ )
					touch = in[tri[e]];
				if ( touch ) {
					PickedElement pe;
					pe.shapeBlock = s->id();
					pe.type = 3;
					pe.e0 = t;
					pe.e1 = -1;
					pe.wA = wv[tri[0]];
					pe.wB = wv[tri[1]];
					pe.wC = wv[tri[2]];
					pe.worldPos = ctr;
					Vector3 n = Vector3::crossproduct( pe.wB - pe.wA, pe.wC - pe.wA );
					n.normalize();
					pe.worldNormal = n;
					applyPick( pe );
					// a marked quad selects / deselects as one face
					const int tj = quadPartnerMap( s->id() ).value( t, -1 );
					PickedElement partner;
					if ( tj >= 0 && buildFacePick( s->id(), tj, partner ) )
						applyPick( partner );
				}
			}
		}
	}
	update();
}

void GLView::invertSelection()
{
	if ( !model || !scene )
		return;
	if ( riggingWeightPaintMode )
		setRiggingWeightPaintBrushEnabled( false );
	if ( vertexPaintMode )
		setVertexPaintBrushEnabled( false );
	if ( segmentPaintMode )
		setSegmentPaintBrushEnabled( false );
	recordSelection();

	if ( !editMode ) {
		// object mode: every selectable shape not currently selected
		QSet<int> universe;
		for ( Shape * s : scene->shapes )
			if ( s && !s->isHidden() )
				universe.insert( s->id() );
		QSet<int> sel = universe - objSelection;
		objSelection = sel;
		objActive = ( objActive >= 0 && sel.contains( objActive ) )
		            ? objActive : ( sel.isEmpty() ? -1 : *sel.constBegin() );
		emit objectSelectionChanged();
		emit gizmoStatus( tr( "Inverted selection (%1 object(s))" ).arg( sel.size() ) );
		update();
		return;
	}

	// edit mode: invert per enabled pick mode over the edited shapes
	QHash<int, QSet<int>> selV, selF;
	QHash<int, QSet<qint64>> selE;
	for ( const PickedElement & pe : pickedElems ) {
		if ( pe.type == 1 )
			selV[pe.shapeBlock].insert( pe.e0 );
		else if ( pe.type == 3 )
			selF[pe.shapeBlock].insert( pe.e0 );
		else if ( pe.type == 2 ) {
			int lo = std::min( pe.e0, pe.e1 ), hi = std::max( pe.e0, pe.e1 );
			selE[pe.shapeBlock].insert( ( qint64( lo ) << 32 ) | quint32( hi ) );
		}
	}

	QVector<PickedElement> inv;
	for ( Shape * s : scene->shapes ) {
		if ( !s || s->isHidden() || !editShapeBlocks.contains( s->id() ) )
			continue;
		Transform wt = shapeRenderTrans( s );
		int nv = s->verts.size();
		if ( pickMode & 1 ) {
			const QSet<int> & have = selV.value( s->id() );
			for ( int i = 0; i < nv; i++ ) {
				if ( have.contains( i ) )
					continue;
				PickedElement pe;
				pe.shapeBlock = s->id(); pe.type = 1; pe.e0 = i; pe.e1 = -1;
				pe.worldPos = wt * editVertexLocal( s, i ); pe.wA = pe.wB = pe.wC = pe.worldPos;
				inv.append( pe );
			}
		}
		if ( pickMode & 4 ) {
			const QSet<int> & have = selF.value( s->id() );
			for ( int t = 0; t < s->triangles.size(); t++ ) {
				const Triangle & tri = s->triangles.at( t );
				if ( have.contains( t ) || tri[0] >= nv || tri[1] >= nv || tri[2] >= nv )
					continue;
				PickedElement pe;
				pe.shapeBlock = s->id(); pe.type = 3; pe.e0 = t; pe.e1 = -1;
				pe.wA = wt * editVertexLocal( s, tri[0] );
				pe.wB = wt * editVertexLocal( s, tri[1] );
				pe.wC = wt * editVertexLocal( s, tri[2] );
				pe.worldPos = ( pe.wA + pe.wB + pe.wC ) / 3.0f;
				inv.append( pe );
			}
		}
		if ( pickMode & 2 ) {
			const QSet<qint64> & have = selE.value( s->id() );
			QSet<qint64> seen;
			for ( int t = 0; t < s->triangles.size(); t++ ) {
				const Triangle & tri = s->triangles.at( t );
				for ( int e = 0; e < 3; e++ ) {
					int a = tri[e], b = tri[( e + 1 ) % 3];
					if ( a >= nv || b >= nv )
						continue;
					int lo = std::min( a, b ), hi = std::max( a, b );
					qint64 key = ( qint64( lo ) << 32 ) | quint32( hi );
					if ( seen.contains( key ) )
						continue;
					seen.insert( key );
					if ( have.contains( key ) )
						continue;
					PickedElement pe;
					pe.shapeBlock = s->id(); pe.type = 2; pe.e0 = lo; pe.e1 = hi;
					pe.wA = wt * editVertexLocal( s, lo ); pe.wB = wt * editVertexLocal( s, hi ); pe.wC = pe.wA;
					pe.worldPos = ( pe.wA + pe.wB ) * 0.5f;
					inv.append( pe );
				}
			}
		}
	}
	pickedElems = inv;
	emit gizmoStatus( tr( "Inverted selection (%1 element(s))" ).arg( pickedElems.size() ) );
	update();
}

void GLView::checkerDeselect( int nth, int offset, bool armPanel )
{
	// Blender Checker Deselect: drop every Nth element of the selection.
	// Order = the selection's own order (click / box-scan order), not
	// Blender's connectivity walk — good enough for the alternating pattern.
	if ( !editMode || pickedElems.size() < 2 ) {
		emit gizmoStatus( tr( "Checker Deselect needs at least two selected elements" ) );
		return;
	}
	const QVector<PickedElement> seed = pickedElems;
	nth = std::max( nth, 2 );
	QVector<PickedElement> kept;
	kept.reserve( pickedElems.size() );
	for ( int i = 0; i < pickedElems.size(); i++ )
		if ( ( ( i + offset ) % nth ) != 0 )
			kept.append( pickedElems.at( i ) );
	const int dropped = pickedElems.size() - kept.size();
	pickedElems = kept;
	if ( armPanel && model && model->undoStack ) {
		lastOpExRerun = [this]( const QVector<TlOpParam> & ps ) {
			checkerDeselect( int( ps.value( 0 ).value + 0.5 ), int( ps.value( 1 ).value + 0.5 ), false );
		};
		QVector<TlOpParam> ps( 2 );
		ps[0].label = tr( "Deselect every Nth" );
		ps[0].type = TlOpParam::Int;
		ps[0].value = nth;
		ps[0].mn = 2.0;
		ps[0].mx = 100.0;
		ps[0].step = 1.0;
		ps[1].label = tr( "Offset" );
		ps[1].type = TlOpParam::Int;
		ps[1].value = offset;
		ps[1].mn = 0.0;
		ps[1].mx = 100.0;
		ps[1].step = 1.0;
		armOperatorPanelEx( tr( "Checker Deselect" ), ps, 0, seed );
	}
	emit gizmoStatus( tr( "Checker Deselect: %1 deselected, %2 kept" )
		.arg( dropped ).arg( pickedElems.size() ) );
	update();
}

void GLView::repeatLastOperator()
{
	// Blender Repeat Last (Shift+R): run the last panel operator again with
	// its current parameter values, on the CURRENT selection — a fresh
	// application, not the panel's undo-and-adjust
	if ( !lastOpExRerun ) {
		emit gizmoStatus( tr( "Repeat Last: no repeatable operator yet (adjust-panel operators only)" ) );
		return;
	}
	lastOpExRerun( lastOpExParams );
}

// Selection undo: a small dedicated history so any selection (click, box, invert, select-all) can be reverted
// with Ctrl+Z.
static void tlSyncSelUndo( NifModel * model, QVector<GLView::SelState> & u,
                           QVector<GLView::SelState> & r, int & syncedIndex )
{
	int mi = ( model && model->undoStack ) ? model->undoStack->index() : -1;
	if ( mi != syncedIndex ) {
		u.clear();
		r.clear();
		syncedIndex = mi;
	}
}

void GLView::recordSelection()
{
	tlSyncSelUndo( model, selUndo, selRedo, selUndoModelIndex );
	selRedo.clear();
	selUndo.append( SelState{ pickedElems, objSelection, objActive } );
	if ( selUndo.size() > 128 )
		selUndo.remove( 0, selUndo.size() - 128 );
	// Every element-selection mutator snapshots first, so this is the one
	// choke point where external mirrors (the UV editor) can be notified.
	// Deferred: the mutation itself happens after this call returns.
	scheduleElementSelectionNotify();
}

void GLView::scheduleElementSelectionNotify()
{
	if ( elemSelNotifyPending )
		return;
	elemSelNotifyPending = true;
	QTimer::singleShot( 0, this, [this]() {
		elemSelNotifyPending = false;
		emit elementSelectionChanged();
	} );
}

void GLView::setElementSelectionExternal( int shapeBlock, const QVector<PickedElement> & elems, int mode )
{
	if ( !editMode )
		return;
	recordSelection();
	QVector<PickedElement> kept;
	kept.reserve( pickedElems.size() + elems.size() );
	for ( const PickedElement & pe : std::as_const( pickedElems ) )
		if ( pe.shapeBlock != shapeBlock )
			kept << pe;
	kept += elems;
	pickedElems = kept;
	if ( mode >= 1 && mode <= 3 && pickMode != mode ) {
		pickMode = mode;
		emit pickModeChanged( mode );
	}
	refreshPickedElementPositions();
	update();
}

void GLView::setElementPickMode( int mode )
{
	if ( mode < 0 || mode > 3 || mode == pickMode )
		return;
	pickMode = mode;
	emit pickModeChanged( mode );
	update();
}

bool GLView::hasSelectionUndo()
{
	tlSyncSelUndo( model, selUndo, selRedo, selUndoModelIndex );
	return !selUndo.isEmpty();
}

bool GLView::hasSelectionRedo()
{
	tlSyncSelUndo( model, selUndo, selRedo, selUndoModelIndex );
	return !selRedo.isEmpty();
}

bool GLView::selectionUndo()
{
	if ( !hasSelectionUndo() )
		return false;
	selRedo.append( SelState{ pickedElems, objSelection, objActive } );
	SelState s = selUndo.takeLast();
	pickedElems = s.picked;
	objSelection = s.objSel;
	objActive = s.objActive;
	if ( !editMode )
		emit objectSelectionChanged();
	scheduleElementSelectionNotify();
	emit gizmoStatus( tr( "Undo selection" ) );
	update();
	return true;
}

bool GLView::selectionRedo()
{
	if ( !hasSelectionRedo() )
		return false;
	selUndo.append( SelState{ pickedElems, objSelection, objActive } );
	SelState s = selRedo.takeLast();
	pickedElems = s.picked;
	objSelection = s.objSel;
	objActive = s.objActive;
	if ( !editMode )
		emit objectSelectionChanged();
	scheduleElementSelectionNotify();
	emit gizmoStatus( tr( "Redo selection" ) );
	update();
	return true;
}

/*! The nearest NiAVObject of a block, or -1. The one promotion rule the whole
 *  hide mechanism shares: a property, a texture set or a shader has no node of
 *  its own, so hiding one means hiding the shape that owns it. */
int GLView::hideTargetBlock( int b ) const
{
	if ( !model )
		return -1;
	while ( b >= 0 && !model->blockInherits( model->getBlockIndex( b ), "NiAVObject" ) )
		b = model->getParent( b );
	return b;
}

//! Hide, Blender-style (H). ONE implementation, and the Block List's H, the Block List's eye glyph, the
//! viewport's H and both context menus all reach the scene through it.
void GLView::hideSelected()
{
	if ( !model )
		return;
	QList<int> targets;
	for ( int b : objSelection ) {
		const int t = hideTargetBlock( b );
		if ( t >= 0 && !targets.contains( t ) )
			targets.append( t );
	}
	if ( targets.isEmpty() && scene->currentBlock.isValid() ) {
		const int t = hideTargetBlock( model->getBlockNumber( QModelIndex( scene->currentBlock ) ) );
		if ( t >= 0 )
			targets.append( t );
	}
	if ( targets.isEmpty() )
		return;
	for ( int t : targets )
		scene->hiddenNodes.insert( t );
	updateDimmedBlocks();
	if ( targets.size() == 1 )
		emit gizmoStatus( tr( "Hid node %1 (Alt+H to reveal all)" ).arg( targets.first() ) );
	else
		emit gizmoStatus( tr( "Hid %1 nodes (Alt+H to reveal all)" ).arg( targets.size() ) );
	update();
}

//! Hide or reveal one block's subtree. The eye glyph's whole implementation.
void GLView::setBlockHidden( int block, bool hidden )
{
	const int t = hideTargetBlock( block );
	if ( t < 0 )
		return;
	if ( hidden == scene->hiddenNodes.contains( t ) )
		return;
	if ( hidden )
		scene->hiddenNodes.insert( t );
	else
		scene->hiddenNodes.remove( t );
	updateDimmedBlocks();
	emit gizmoStatus( hidden ? tr( "Hid node %1 (Alt+H to reveal all)" ).arg( t )
	                         : tr( "Revealed node %1" ).arg( t ) );
	update();
}

//! Draw one block's subtree see-through, or stop. The disc glyph's whole
//! implementation; see Scene::ghostNodes for why it is the X-ray blend.
void GLView::setBlockGhosted( int block, bool ghost )
{
	const int t = hideTargetBlock( block );
	if ( t < 0 )
		return;
	if ( ghost == scene->ghostNodes.contains( t ) )
		return;
	if ( ghost )
		scene->ghostNodes.insert( t );
	else
		scene->ghostNodes.remove( t );
	updateDimmedBlocks();
	emit gizmoStatus( ghost ? tr( "Node %1 draws see-through" ).arg( t )
	                        : tr( "Node %1 draws solid again" ).arg( t ) );
	update();
}

bool GLView::isBlockHidden( int block ) const
{
	const int t = hideTargetBlock( block );
	return t >= 0 && scene->hiddenNodes.contains( t );
}

bool GLView::isBlockGhosted( int block ) const
{
	const int t = hideTargetBlock( block );
	return t >= 0 && scene->ghostNodes.contains( t );
}

void GLView::unhideAll()
{
	if ( scene->hiddenNodes.isEmpty() )
		return;
	scene->hiddenNodes.clear();
	updateDimmedBlocks();
	emit gizmoStatus( tr( "Revealed all hidden nodes" ) );
	update();
}

void GLView::updateDimmedBlocks()
{
	if ( !model )
		return;
	QSet<qint32> dim, ghostDim;
	// a block is dimmed if it, or any ancestor, is a hidden node; the same walk
	// answers the see-through set, so the Block List's two glyphs read the same
	// inheritance the renderer does (Node::isHidden / Node::isGhosted)
	if ( !scene->hiddenNodes.isEmpty() || !scene->ghostNodes.isEmpty() ) {
		for ( int b = 0; b < model->getBlockCount(); b++ ) {
			for ( int p = b; p >= 0; p = model->getParent( p ) ) {
				if ( scene->hiddenNodes.contains( p ) )
					dim.insert( b );
				if ( scene->ghostNodes.contains( p ) )
					ghostDim.insert( b );
			}
		}
	}
	model->dimmedBlocks = dim;
	model->dimmedGhostBlocks = ghostDim;
	model->hiddenBlocks = QSet<qint32>( scene->hiddenNodes.begin(), scene->hiddenNodes.end() );
	model->ghostBlocks = QSet<qint32>( scene->ghostNodes.begin(), scene->ghostNodes.end() );
	// Scene::bounds() only counts visible nodes but is invalidated solely by
	// Scene::transform(), which early-outs while the camera is idle - so
	// without this every hide/unhide kept the pre-hide extent.
	if ( scene )
		scene->invalidateBounds();
	emit hiddenNodesChanged();
}

Shape * GLView::shapeForBlock( int b ) const
{
	for ( Shape * s : scene->shapes ) {
		if ( s && s->id() == b )
			return s;
	}
	return nullptr;
}

void GLView::selectLinked( bool flatOnly, float maxAngleDeg )
{
	const float cosThresh = std::cos( deg2rad( std::max( maxAngleDeg, 0.0f ) ) );
	if ( !editMode || pickedElems.isEmpty() )
		return;
	if ( riggingWeightPaintMode )
		setRiggingWeightPaintBrushEnabled( false );
	if ( vertexPaintMode )
		setVertexPaintBrushEnabled( false );
	if ( segmentPaintMode )
		setSegmentPaintBrushEnabled( false );
	QVector<PickedElement> preGrowSel = pickedElems;	// restored by the redo panel

	// seed triangles and vertices per shape from the current selection
	QHash<int, QSet<int>> seedTris, seedVerts;
	for ( const auto & pe : pickedElems ) {
		if ( pe.type == 3 )
			seedTris[pe.shapeBlock].insert( pe.e0 );
		else if ( pe.type == 1 )
			seedVerts[pe.shapeBlock].insert( pe.e0 );
		else if ( pe.type == 2 ) {
			seedVerts[pe.shapeBlock].insert( pe.e0 );
			seedVerts[pe.shapeBlock].insert( pe.e1 );
		}
	}

	QSet<int> shapes;
	for ( int k : seedTris.keys() )
		shapes.insert( k );
	for ( int k : seedVerts.keys() )
		shapes.insert( k );

	// pickMode is a bitmask (1 vertex, 2 edge, 4 face), while PickedElement stores element types as 1/2/3.
	int outType = flatOnly ? 3 : ( ( pickMode & 4 ) ? 3 : ( ( pickMode & 2 ) ? 2 : 1 ) );

	for ( int sb : shapes ) {
		Shape * s = shapeForBlock( sb );
		if ( !s || s->triangles.isEmpty() )
			continue;
		int nv = s->verts.size();

		// vertex -> incident triangles
		QHash<int, QVector<int>> vtris;
		for ( int ti = 0; ti < s->triangles.size(); ti++ ) {
			const Triangle & t = s->triangles.at( ti );
			if ( t[0] >= nv || t[1] >= nv || t[2] >= nv )
				continue;
			vtris[t[0]].append( ti );
			vtris[t[1]].append( ti );
			vtris[t[2]].append( ti );
		}

		auto triNormal = [&]( int ti ) {
			const Triangle & t = s->triangles.at( ti );
			Vector3 n = Vector3::crossproduct( editVertexLocal( s, t[1] ) - editVertexLocal( s, t[0] ),
				editVertexLocal( s, t[2] ) - editVertexLocal( s, t[0] ) );
			n.normalize();
			return n;
		};

		// seed triangle set (from selected faces and the triangles around seed verts)
		QSet<int> seed = seedTris.value( sb );
		for ( int v : seedVerts.value( sb ) )
			for ( int ti : vtris.value( v ) )
				seed.insert( ti );
		if ( seed.isEmpty() )
			continue;

		// flood fill by shared vertices (optionally only across coplanar faces)
		QSet<int> comp = seed;
		QList<int> stack = seed.values();
		while ( !stack.isEmpty() ) {
			int ti = stack.takeLast();
			Vector3 nt = triNormal( ti );
			const Triangle & t = s->triangles.at( ti );
			for ( int c = 0; c < 3; c++ ) {
				for ( int nb : vtris.value( t[c] ) ) {
					if ( comp.contains( nb ) )
						continue;
					if ( flatOnly && Vector3::dotproduct( triNormal( nb ), nt ) < cosThresh )
						continue;	// only grow across faces within maxAngleDeg
					comp.insert( nb );
					stack.append( nb );
				}
			}
		}

		Transform wt = shapeRenderTrans( s );
		auto already = [&]( const PickedElement & pe ) { return pickedElems.indexOf( pe ) >= 0; };

		if ( outType == 3 ) {
			for ( int ti : comp ) {
				const Triangle & t = s->triangles.at( ti );
				PickedElement pe;
				pe.shapeBlock = sb;
				pe.type = 3;
				pe.e0 = ti;
				pe.wA = wt * editVertexLocal( s, t[0] );
				pe.wB = wt * editVertexLocal( s, t[1] );
				pe.wC = wt * editVertexLocal( s, t[2] );
				pe.worldPos = ( pe.wA + pe.wB + pe.wC ) / 3.0f;
				Vector3 n = Vector3::crossproduct( pe.wB - pe.wA, pe.wC - pe.wA );
				n.normalize();
				pe.worldNormal = n;
				if ( !already( pe ) )
					pickedElems.append( pe );
			}
		} else if ( outType == 1 ) {
			QSet<int> vs;
			for ( int ti : comp ) {
				const Triangle & t = s->triangles.at( ti );
				vs.insert( t[0] );
				vs.insert( t[1] );
				vs.insert( t[2] );
			}
			for ( int vi : vs ) {
				PickedElement pe;
				pe.shapeBlock = sb;
				pe.type = 1;
				pe.e0 = vi;
				pe.worldPos = wt * editVertexLocal( s, vi );
				pe.wA = pe.wB = pe.wC = pe.worldPos;
				if ( !already( pe ) )
					pickedElems.append( pe );
			}
		} else {
			QSet<QPair<int, int>> edges;
			for ( int ti : comp ) {
				const Triangle & t = s->triangles.at( ti );
				for ( int e = 0; e < 3; e++ ) {
					int a = t[e], b = t[( e + 1 ) % 3];
					edges.insert( qMakePair( std::min( a, b ), std::max( a, b ) ) );
				}
			}
			for ( const auto & ed : edges ) {
				PickedElement pe;
				pe.shapeBlock = sb;
				pe.type = 2;
				pe.e0 = ed.first;
				pe.e1 = ed.second;
				pe.wA = wt * editVertexLocal( s, ed.first );
				pe.wB = wt * editVertexLocal( s, ed.second );
				pe.wC = pe.wA;
				pe.worldPos = ( pe.wA + pe.wB ) / 2.0f;
				if ( !already( pe ) )
					pickedElems.append( pe );
			}
		}
	}

	if ( flatOnly && pickMode != 4 ) {
		pickMode = 4;	// switch to face mode without clearing the new selection
		emit pickModeChanged( pickMode );
	}
	emit gizmoStatus( tr( "Selected linked: %1 element(s)" ).arg( pickedElems.size() ) );
	// Redo Panel v2 (only the by-angle variant): pure selection op, nothing
	// on the undo stack — the reapply just restores the seed and re-grows
	if ( flatOnly ) {
		lastOpExRerun = [this]( const QVector<TlOpParam> & ps ) {
			selectLinked( true, float( ps.value( 0 ).value ) );
		};
		QVector<TlOpParam> ps( 1 );
		ps[0].label = tr( "Sharpness°" );
		ps[0].type = TlOpParam::Float;
		ps[0].value = maxAngleDeg;
		ps[0].mn = 0.0;
		ps[0].mx = 180.0;
		ps[0].step = 1.0;
		ps[0].decimals = 1;
		armOperatorPanelEx( tr( "Select Linked by Angle" ), ps, 0, preGrowSel );
	}
	update();
}

void GLView::setPickMode( int m )
{
	if ( m == pickMode )
		return;
	pickMode = m;	// bitmask: 1 vertex, 2 edge, 4 face (may be combined)
	emit pickModeChanged( pickMode );
	update();
}

void GLView::snapSelectionToGrid()
{
	if ( !model || pickedElems.isEmpty() )
		return;
	QHash<int, QSet<int>> byShape = pickedVertexRefs();
	if ( byShape.isEmpty() )
		return;
	float step = std::max( gizmoSnapStep, 0.0001f );

	nifSnapshotOp( model, tr( "Snap selection to grid" ), [&]() {
		for ( auto it = byShape.constBegin(); it != byShape.constEnd(); it++ ) {
			QModelIndex iShape = model->getBlockIndex( it.key() );
			Node * n = scene->getNode( model, iShape );
			Shape * shape = shapeForBlock( it.key() );
			if ( !n || !shape )
				continue;
			Transform wt = shapeRenderTrans( n );
			float sc = ( wt.scale != 0.0f ) ? wt.scale : 1.0f;
			for ( int vi : it.value() ) {
				Vector3 local;
				if ( !tlGetVertexLocal( model, iShape, vi, local ) )
					continue;
				Vector3 world = wt * ( editDeformedCageActive() ? shape->skinVertex( vi, local ) : local );
				for ( int c = 0; c < 3; c++ )
					world[c] = std::round( world[c] / step ) * step;
				Vector3 cageLocal = wt.rotation.inverted() * ( ( world - wt.translation ) * ( 1.0f / sc ) );
				Vector3 rawLocal;
				if ( editVertexRawLocal( shape, vi, cageLocal, rawLocal ) )
					tlSetVertexLocal( model, iShape, vi, rawLocal );
			}
		}
	} );
	modelChanged();
}

void GLView::showSnapMenu()
{
	AutoCloseMenu m;
	m.addSection( tr( "Snap" ) );
	QAction * aSelGrid = m.addAction( tr( "Selection to Grid" ) );
	QAction * aSelCur  = m.addAction( tr( "Selection to Cursor" ) );
	QAction * aSelOrig = m.addAction( editMode ? tr( "Selection to Node Origin" ) : tr( "Selection to Active" ) );
	// edit mode: the active element (last picked) is a separate snap target
	QAction * aSelAct = editMode ? m.addAction( tr( "Selection to Active" ) ) : nullptr;
	m.addSeparator();
	QAction * aCurSel  = m.addAction( tr( "Cursor to Selected" ) );
	QAction * aCurOrig = m.addAction( tr( "Cursor to World Origin" ) );
	QAction * aCurNode = m.addAction( editMode ? tr( "Cursor to Node Origin" ) : tr( "Cursor to Active" ) );
	QAction * aCurAct = editMode ? m.addAction( tr( "Cursor to Active" ) ) : nullptr;
	QAction * aCurGrid = m.addAction( tr( "Cursor to Grid" ) );

	// object mode works on the selected objects' origins instead of vertices
	bool hasSel = editMode ? !pickedElems.isEmpty() : !objSelection.isEmpty();
	aSelGrid->setEnabled( hasSel );
	aSelCur->setEnabled( hasSel );
	aSelOrig->setEnabled( editMode ? hasSel : ( objActive >= 0 && objSelection.size() > 1 ) );
	if ( aSelAct )
		aSelAct->setEnabled( hasSel && pickedElems.size() > 1 );
	if ( aCurAct )
		aCurAct->setEnabled( hasSel );
	if ( !editMode ) {
		aCurSel->setEnabled( hasSel );
		aCurNode->setEnabled( objActive >= 0 );
	}

	auto objOrigin = [this]( int b ) {
		Node * nd = scene->getNode( model, model->getBlockIndex( b ) );
		return nd ? nd->worldTrans().translation : Vector3();
	};
	auto objSelectionAvg = [this, &objOrigin]() {
		Vector3 sum;
		int n = 0;
		for ( int b : objSelection ) {
			sum += objOrigin( b );
			n++;
		}
		return ( n > 0 ) ? ( sum / float( n ) ) : Vector3();
	};

	// average origin of the node(s) owning the current selection
	auto nodeOriginAvg = [this]() {
		QSet<int> shapes;
		for ( const auto & pe : pickedElems )
			if ( pe.shapeBlock >= 0 )
				shapes.insert( pe.shapeBlock );
		if ( shapes.isEmpty() && editShapeBlock >= 0 )
			shapes.insert( editShapeBlock );
		Vector3 sum;
		int n = 0;
		for ( int sb : shapes ) {
			Node * nd = scene->getNode( model, model->getBlockIndex( sb ) );
			if ( nd ) {
				sum += nd->worldTrans().translation;
				n++;
			}
		}
		return ( n > 0 ) ? ( sum / float( n ) ) : Vector3();
	};

	QAction * r = m.exec( QCursor::pos() );
	if ( !r )
		return;
	if ( r == aSelGrid ) {
		if ( editMode ) {
			snapSelectionToGrid();
		} else {
			float step = std::max( gizmoSnapStep, 0.0001f );
			ChangeValueCommand::createTransaction();
			for ( int b : objSelection ) {
				Vector3 wp = objOrigin( b );
				for ( int c = 0; c < 3; c++ )
					wp[c] = std::round( wp[c] / step ) * step;
				snapBlockWorldPos( b, wp );
			}
		}
	} else if ( r == aSelCur ) {
		if ( editMode ) {
			movePickedVertsToCursor();
		} else {
			ChangeValueCommand::createTransaction();
			for ( int b : objSelection )
				snapBlockWorldPos( b, cursorPos );
		}
	} else if ( r == aSelOrig ) {
		if ( editMode ) {
			Vector3 saved = cursorPos;
			cursorPos = nodeOriginAvg();	// reuse the move-to-cursor path
			movePickedVertsToCursor();
			cursorPos = saved;
		} else {
			Vector3 tgt = objOrigin( objActive );
			ChangeValueCommand::createTransaction();
			for ( int b : objSelection ) {
				if ( b != objActive )
					snapBlockWorldPos( b, tgt );
			}
		}
	} else if ( aSelAct && r == aSelAct ) {
		// collapse the selection onto the active (last picked) element
		Vector3 saved = cursorPos;
		cursorPos = pickedElems.constLast().worldPos;
		movePickedVertsToCursor();	// reuse the move-to-cursor path
		cursorPos = saved;
	} else if ( aCurAct && r == aCurAct ) {
		cursorPos = pickedElems.constLast().worldPos;
		update();
	} else if ( r == aCurSel ) {
		cursorPos = editMode ? pickedMedian() : objSelectionAvg();
		update();
	} else if ( r == aCurOrig ) {
		cursorPos = Vector3();
		update();
	} else if ( r == aCurNode ) {
		cursorPos = editMode ? nodeOriginAvg() : objOrigin( objActive );
		update();
	} else if ( r == aCurGrid ) {
		float step = std::max( gizmoSnapStep, 0.0001f );
		for ( int c = 0; c < 3; c++ )
			cursorPos[c] = std::round( cursorPos[c] / step ) * step;
		update();
	}
}

QModelIndex parent( QModelIndex ix, QModelIndex xi )
{
	ix = ix.sibling( ix.row(), 0 );
	xi = xi.sibling( xi.row(), 0 );

	while ( ix.isValid() ) {
		QModelIndex x = xi;

		while ( x.isValid() ) {
			if ( ix == x )
				return ix;

			x = x.parent();
		}

		ix = ix.parent();
	}

	return QModelIndex();
}

void GLView::dataChanged( const QModelIndex & idx, const QModelIndex & xdi )
{
	invalidateOverlayCaches();

	if ( doCompile )
		return;

	if ( model && idx == model->getRootIndex() && xdi == idx ) {
		modelChanged();
		return;
	}

	QModelIndex ix = idx;

	if ( idx == xdi ) {
		if ( idx.column() != 0 )
			ix = idx.sibling( idx.row(), 0 );
	} else {
		ix = ::parent( idx, xdi );
	}

	if ( ix.isValid() ) {
		scene->update( model, idx );
		update();
	} else {
		modelChanged();
	}
}

void GLView::modelChanged()
{
	wwVkDirectSceneClearCache();
	invalidateOverlayCaches();

	// keep the pose skeleton in step with the model: bones (and their block
	// numbers) change on any reload, so a stale poseBones list would draw and
	// pick the wrong nodes — or nothing, if it was built on an empty model.
	if ( poseMode ) {
		refreshPoseBones();
		if ( poseRestPose.isEmpty() )
			capturePoseRest();
	}

	if ( doCompile )
		return;

	cellStreamTrace( QStringLiteral( "the view makes the scene again (model changed)" ) );
	doCompile = 1;
	//doCenter  = true;
	update();
}

void GLView::modelLinked()
{
	if ( doCompile )
		return;

	cellStreamTrace( QStringLiteral( "the view makes the scene again (links changed)" ) );
	doCompile = 1; //scene->update( model, QModelIndex() );
	update();
}

void GLView::modelDestroyed()
{
	setNif( nullptr );
}


/*
 * UI
 */

void GLView::setAnimSpeed( float speed )
{
	animSpeed = speed;
	// The Reverse control and a ping-pong cannot both own the direction. This is
	// the explicit one, so it wins outright: asking for -1x mid-ping-pong has to
	// play backwards, not "the other way from whichever way it happened to be".
	animDir = 1.0f;
}

void GLView::announceSequenceCycle()
{
	animDir = 1.0f;
	const int ct = scene ? scene->cycleType() : int( Scene::CycleLoop );
	emit sequenceCycleChanged( ct, ct != Scene::CycleClamp );
}

//! Scrub the scene, or the physics recording when there is one:
//! A physics recording IS a timeline: a run of poses at a fixed rate, scrubbed back and forth to find the frame
//! worth keeping.
void GLView::setSceneTime( float t )
{
	if ( physicsRecordingRange() > 0.0f ) {
		physicsPreview.seek( int( std::lround( t * double( PHYSICS_RECORD_FPS ) ) ) );
		setCollisionPreview( physicsPreview.soup() );
		time = t;
		update();
		emit sceneTimeChanged( time, 0.0f, physicsRecordingRange() );
		return;
	}
	time = t;
	update();
	emit sceneTimeChanged( time, scene->timeMin(), scene->timeMax() );
}

/*! Seconds of physics recording available, or 0 when there is none.
 *
 * One frame is not a range -- a ruler from 0 to 0 has nothing to scrub -- so a
 * recording only takes the timeline over once it has two.
 */
float GLView::physicsRecordingRange() const
{
	if ( !physicsPreview.active() || physicsPreview.frameCount() < 2 )
		return 0.0f;
	return float( physicsPreview.frameCount() - 1 ) / PHYSICS_RECORD_FPS;
}

/*! Tell the timeline the recording's extent changed.
 *
 * Called as frames accumulate and when one is dropped, so the ruler grows with
 * the recording instead of showing the length it had when the dock last asked.
 */
void GLView::refreshPhysicsTimeline()
{
	const float range = physicsRecordingRange();
	if ( range > 0.0f )
		emit sceneTimeChanged( std::min( time, range ), 0.0f, range );
	else
		emit sceneTimeChanged( time, scene->timeMin(), scene->timeMax() );
}

void GLView::setSceneSequence( const QString & seqname )
{
	// Update UI
	QAction * action = qobject_cast<QAction *>(sender());
	if ( !action ) {
		// Called from self and not UI
		emit sequenceChanged( seqname );
	}

	scene->setSequence( seqname );
	time = scene->timeMin();
	announceSequenceCycle();
	emit sceneTimeChanged( time, scene->timeMin(), scene->timeMax() );
	update();
}

void GLView::clearSceneSequence()
{
	if ( !scene )
		return;
	scene->setSequence( QString() );
	announceSequenceCycle();
	// The rebuild is the whole operation:
	// A sequence does not "play": selecting one BINDS its interpolators onto the controllers its Controlled
	// Blocks name, and those bindings stay bound.
	if ( model )
		scene->update( model, QModelIndex() );
	time = scene->timeMin();
	emit sequenceChanged( QString() );
	emit sceneTimeChanged( time, scene->timeMin(), scene->timeMax() );
	update();
}

// TODO: Multiple user views, ala Recent Files
void GLView::saveUserView()
{
	userViewRot = Rot;
	userViewPos = Pos;
	userViewDist = Dist;
	userViewSaved = true;
}

void GLView::loadUserView()
{
	if ( !userViewSaved )
		return;
	setRotation( userViewRot[0], userViewRot[1], userViewRot[2] );
	setPosition( userViewPos );
	setDistance( userViewDist );
}

inline bool GLView::kbd( int n ) const
{
	return bool( kbdState & ( 1ULL << n ) );
}

void GLView::advanceGears()
{
	updatePending -= (unsigned char) bool( updatePending );

	std::chrono::steady_clock::time_point t = std::chrono::steady_clock::now();
	float dT = float( std::chrono::duration_cast< std::chrono::microseconds >( t - lastTime ).count() ) * 0.000001f;
	lastTime = t;

	if ( !isVisible() )
		return;
	wwCellStreamFrame();   // a few ms of the cells round the camera a frame
	if ( wwCellFlickerWantsFrames( scene ) )
		update();	// a flickering lamp needs a frame every tick
	if ( wwCellWorldAnimWantsFrames( scene ) )
		update();	// the world clock moves the cell
	if ( wwLookdevWeatherChanging() )
		update();	// a weather change blends a little every frame
	if ( wwCellPrecipWantsFrames( scene ) )
		update();	// precipitation falls (never with its clock pinned)
	if ( CellFarGround::wantsFrames( scene ) )
		update();	// far ground pages still painting or fading in

	dT = std::clamp< float >( dT, 0.0f, 1.0f );
	physicsTick( dT );
	if ( ( animState & AnimEnabled ) && ( animState & AnimPlay )
		&& scene->timeMin() != scene->timeMax() )
	{
		time += dT * animSpeed * animDir;

		// Reverse playback is just a negative animSpeed, so BOTH ends need the wrap logic - a sequence run
		// backwards finishes at timeMin.
		const bool reverse = ( animSpeed * animDir < 0.0f );
		const bool finished = reverse ? ( time < scene->timeMin() )
									  : ( time > scene->timeMax() );
		const float wrapTo = reverse ? scene->timeMax() : scene->timeMin();

		if ( finished ) {
			if ( ( animState & AnimSwitch ) && !scene->animGroups.isEmpty() ) {
				int ix = scene->animGroups.indexOf( scene->animGroup );

				if ( ++ix >= scene->animGroups.count() )
					ix -= scene->animGroups.count();

				setSceneSequence( scene->animGroups.value( ix ) );
			} else if ( ( animState & AnimLoop )
						&& scene->cycleType() == Scene::CycleReverse ) {
				// CYCLE_REVERSE ping-pongs: it does not restart, it turns round.
				time = reverse ? scene->timeMin() : scene->timeMax();
				animDir = -animDir;
			} else if ( animState & AnimLoop ) {
				time = wrapTo;
			} else {
				// Animation has completed and is not looping
				//	or cycling through animations.
				// Reset time and state and then inform UI it has stopped.
				time = wrapTo;
				animState &= ~AnimPlay;
				emit sequenceStopped();
			}
		} else {
			// Animation is not done yet
		}

		emit sceneTimeChanged( time, scene->timeMin(), scene->timeMax() );
		update();
	}

	// the camera moves at most 0.1 s a tick, so a stalled frame or a spell away is never one long jump
	dT = wwFlyTickSeconds( dT );
	float	rotateStep = cfg.rotSpd * dT;
	// Fix movement speed for Starfield scale
	dT *= scale();
	float	moveStep = cfg.moveSpd * dT;
	// Blender fly mode: scroll wheel sets the base speed, Shift boosts it
	if ( freeCamera ) {
		moveStep *= freeCamSpeed;
		if ( kbd( Key_Shift ) )
			moveStep *= 4.0f;
	}

	// TODO: Some kind of input class for choosing the appropriate
	// keys based on user preferences of what app they would like to
	// emulate for the control scheme
	// Rotation
	if ( kbd( Key_Shift ) && !frontalLight ) {
		if ( kbd( Key_RotateUp ) )    rotateLight( -rotateStep, 0.0f );
		if ( kbd( Key_RotateDown ) )  rotateLight( rotateStep, 0.0f );
		if ( kbd( Key_RotateLeft ) )  rotateLight( 0.0f, -rotateStep );
		if ( kbd( Key_RotateRight ) ) rotateLight( 0.0f, rotateStep );
	} else {
		if ( kbd( Key_RotateUp ) )    rotate( -rotateStep, 0, 0 );
		if ( kbd( Key_RotateDown ) )  rotate( rotateStep, 0, 0 );
		if ( kbd( Key_RotateLeft ) )  rotate( 0, 0, -rotateStep );
		if ( kbd( Key_RotateRight ) ) rotate( 0, 0, rotateStep );
	}

	// Movement
	if ( kbd( Key_MoveLeft ) ) move( moveStep, 0, 0 );
	if ( kbd( Key_MoveRight ) ) move( -moveStep, 0, 0 );
	if ( kbd( Key_MoveForward ) ) move( 0, 0, moveStep );
	if ( kbd( Key_MoveBack ) ) move( 0, 0, -moveStep );
	if ( kbd( Key_MoveDown ) ) move( 0, moveStep, 0 );
	if ( kbd( Key_MoveUp ) ) move( 0, -moveStep, 0 );

	// Focal Length
	if ( kbd( Key_ZoomIn ) )   setZoom( Zoom * std::sqrt( Settings::zoomOutScale ) );
	if ( kbd( Key_ZoomOut ) )  setZoom( Zoom * std::sqrt( Settings::zoomInScale ) );

	if ( mouseMov[0] != 0 || mouseMov[1] != 0 || mouseMov[2] != 0 ) {
		move( mouseMov[0], mouseMov[1], mouseMov[2] );
		mouseMov = Vector3();
	}

	if ( mouseRot[0] != 0 || mouseRot[1] != 0 || mouseRot[2] != 0 ) {
		rotate( mouseRot[0], mouseRot[1], mouseRot[2] );
		mouseRot = Vector3();
	}

	// update display without movement
	if ( kbd( Key_Update ) ) update();
}


//! The scene rendered offscreen at 2^shift times the viewport size.
QString GLView::wwGpuMs( int frames )
{
	if ( frames <= 0 || !context() )
		return QStringLiteral( "gpums refused: no frames or no context" );
	makeCurrent();
	QOpenGLExtraFunctions * xf = context()->extraFunctions();
	if ( !xf )
		return QStringLiteral( "gpums refused: no GL 3 functions" );
	/* GL_TIMESTAMP pairs, not one GL_TIME_ELAPSED query: elapsed queries cannot nest, so a pass inside
	 * paintGL that timed itself with one ended this query early (contact shadows on read 13 ms of a 45 ms frame). */
	using QueryCounterFn = void ( QOPENGLF_APIENTRYP )( GLuint, GLenum );
	using QueryU64Fn = void ( QOPENGLF_APIENTRYP )( GLuint, GLenum, GLuint64 * );
	const auto queryCounter = reinterpret_cast<QueryCounterFn>( context()->getProcAddress( "glQueryCounter" ) );
	const auto queryU64 = reinterpret_cast<QueryU64Fn>( context()->getProcAddress( "glGetQueryObjectui64v" ) );
	if ( !queryCounter || !queryU64 ) {
		doneCurrent();
		return QStringLiteral( "gpums refused: no GL_TIMESTAMP queries" );
	}
	constexpr GLenum kTimestamp = 0x8E28;	// GL_TIMESTAMP (GL 3.3, ARB_timer_query)
	constexpr GLenum kTimeElapsed = 0x88BF;	// red WW_SHADOW_RED=elapsedtimer: the old single elapsed query
	const bool elapsedRed = wwEnvStr( "WW_SHADOW_RED" ).split( QChar( ',' ) ).contains( QStringLiteral( "elapsedtimer" ) );
	GLuint q[2] = { 0, 0 };
	xf->glGenQueries( 2, q );
	std::vector<double> gpu, cpu;
	for ( int k = 0; k < frames + 2; k++ ) {
		QElapsedTimer t;
		t.start();
		if ( elapsedRed )
			xf->glBeginQuery( kTimeElapsed, q[0] );
		else
			queryCounter( q[0], kTimestamp );
		paintGL();
		if ( elapsedRed )
			xf->glEndQuery( kTimeElapsed );
		else
			queryCounter( q[1], kTimestamp );
		xf->glFinish();
		GLuint64 t0 = 0, t1 = 0;
		queryU64( q[0], GL_QUERY_RESULT, elapsedRed ? &t1 : &t0 );
		if ( !elapsedRed )
			queryU64( q[1], GL_QUERY_RESULT, &t1 );
		if ( k >= 2 ) {
			gpu.push_back( t1 > t0 ? double( t1 - t0 ) * 1e-6 : 0.0 );
			cpu.push_back( double( t.nsecsElapsed() ) * 1e-6 );
		}
	}
	xf->glDeleteQueries( 2, q );
	doneCurrent();
	auto med = []( std::vector<double> v ) {
		std::sort( v.begin(), v.end() );
		return v[v.size() / 2];
	};
	const auto mm = std::minmax_element( gpu.begin(), gpu.end() );
	return QStringLiteral( "gpums median=%1 min=%2 max=%3 frames=%4 cpums median=%5" ).arg( med( gpu ), 0, 'f', 3 )
		.arg( *mm.first, 0, 'f', 3 ).arg( *mm.second, 0, 'f', 3 ).arg( frames ).arg( med( cpu ), 0, 'f', 3 );
}

// the refocus gate, in the free camera without grabbing the cursor or the focus: a plain move must look
// (control), the first move after FocusIn / WindowActivate / Enter must leave Rot and Pos alone however far
// the cursor jumped, and one gears tick after a 5 s stall moves the camera at most 0.1 s worth.
QString GLView::wwSpawnAt( const Vector3 & eye, float yawDeg )
{
	// a perspective User view at eye height, the orbit pivot 2 x Dist ahead; View > Center still frames the scene
	doCenter = false;
	view = ViewUser;
	perspectiveMode = true;
	Zoom = 1.0;
	Dist = 64.0f;
	Rot = Vector3( -90.0f, 0.0f, yawDeg );
	Matrix m;
	m.fromEuler( deg2rad( Rot[0] ), deg2rad( Rot[1] ), deg2rad( Rot[2] ) );
	Pos = Vector3() - eye + m.inverted() * Vector3( 0.0f, 0.0f, 2.0f * float( Dist ) );
	updateViewpoint();
	update();
	const Vector3 back = viewTransform() * eye;	// the eye must land at the view's origin
	return QStringLiteral( "camera spawn eye %1,%2,%3 yaw %4 | eye residual %5" )
		.arg( double( eye[0] ), 0, 'f', 2 ).arg( double( eye[1] ), 0, 'f', 2 ).arg( double( eye[2] ), 0, 'f', 2 )
		.arg( double( yawDeg ), 0, 'f', 2 ).arg( double( back.length() ), 0, 'f', 3 );
}

bool GLView::wwCameraNow( float eye[3], float rot[3], float & fovDeg, float & dist, float at[3] ) const
{
	const Transform vt = viewTransform();
	const Vector3 e = vt.rotation.inverted() * ( Vector3() - vt.translation );
	for ( int i = 0; i < 3; i++ ) {
		eye[i] = e[i];
		rot[i] = Rot[i];
		at[i] = e[i] - 512.0f * vt.rotation( 2, i );	// row 2 is the view's back axis
	}
	fovDeg = float( cfg.fov / Zoom );
	dist = float( Dist );
	return !wwPathActive && cfg.upAxis == ZAxis;
}

QString GLView::wwCameraGoTo( const float eye[3], const float rot[3], float fovDeg, float dist )
{
	const Vector3 e( eye[0], eye[1], eye[2] );
	doCenter = false;
	if ( view != ViewWalk )
		view = ViewUser;
	perspectiveMode = true;
	Zoom = fovDeg > 0.0f ? std::clamp( double( cfg.fov ) / double( fovDeg ), 0.05, 20.0 ) : Zoom;
	Dist = dist > 0.0f ? dist : 64.0f;
	Rot = Vector3( rot[0], rot[1], rot[2] );
	Matrix m;
	m.fromEuler( deg2rad( Rot[0] ), deg2rad( Rot[1] ), deg2rad( Rot[2] ) );
	Pos = Vector3() - e + ( view != ViewWalk ? m.inverted() * Vector3( 0.0f, 0.0f, 2.0f * float( Dist ) ) : Vector3() );
	updateViewpoint();
	update();
	const Vector3 back = viewTransform() * e;	// the eye must land at the view's origin
	return QStringLiteral( "camera favorite eye %1,%2,%3 rot %4,%5,%6 fov %7 | eye residual %8" )
		.arg( double( eye[0] ), 0, 'f', 2 ).arg( double( eye[1] ), 0, 'f', 2 ).arg( double( eye[2] ), 0, 'f', 2 )
		.arg( double( rot[0] ), 0, 'f', 2 ).arg( double( rot[1] ), 0, 'f', 2 ).arg( double( rot[2] ), 0, 'f', 2 )
		.arg( double( fovDeg ), 0, 'f', 2 ).arg( double( back.length() ), 0, 'f', 3 );
}

/* MODULES1 M11: the camera as the live port's `goto` takes it: the eye (world units), yaw in degrees from +Y (north)
 * toward +X (east), pitch in degrees above the horizon */
QString GLView::wwCameraWhere()
{
	const Transform vt = viewTransform();
	const double sc = vt.scale != 0.0f ? double( vt.scale ) : 1.0;
	double eye[3], fwd[3];
	for ( int a = 0; a < 3; a++ ) {
		double c = 0.0;
		for ( int k = 0; k < 3; k++ )
			c -= double( vt.rotation( k, a ) ) * double( vt.translation[k] );
		eye[a] = c / sc;
		fwd[a] = -double( vt.rotation( 2, a ) );
	}
	const double yaw = std::atan2( fwd[0], fwd[1] ) * 57.29577951308232;
	const double pitch = std::asin( std::clamp( fwd[2], -1.0, 1.0 ) ) * 57.29577951308232;
	const QString g = QStringLiteral( "goto %1 %2 %3 %4 %5" ).arg( eye[0], 0, 'f', 1 ).arg( eye[1], 0, 'f', 1 ).arg( eye[2], 0, 'f', 1 )
		.arg( yaw, 0, 'f', 2 ).arg( pitch, 0, 'f', 2 );
	return QStringLiteral( "camera where: eye %1,%2,%3 yaw %4 pitch %5 | %6" ).arg( eye[0], 0, 'f', 1 ).arg( eye[1], 0, 'f', 1 )
		.arg( eye[2], 0, 'f', 1 ).arg( yaw, 0, 'f', 2 ).arg( pitch, 0, 'f', 2 ).arg( g );
}

QString GLView::wwPlaceCamera( const Vector3 & eye, const Vector3 & at )
{
	Vector3 f = at - eye;
	if ( f.length() <= 0.0f )
		return QStringLiteral( "camera refused (eye == at)" );
	f.normalize();
	Vector3 r( f[1], -f[0], 0.0f );	// f x up(0,0,1)
	if ( r.length() <= 1.0e-6f )
		r = Vector3( 1.0f, 0.0f, 0.0f );
	r.normalize();
	auto err = [&]( float p, float y ) {
		Matrix m;
		m.fromEuler( deg2rad( p ), 0.0f, deg2rad( y ) );
		float e = 0.0f;
		for ( int j = 0; j < 3; j++ )
			e += ( m( 2, j ) + f[j] ) * ( m( 2, j ) + f[j] ) + ( m( 0, j ) - r[j] ) * ( m( 0, j ) - r[j] );
		return e;
	};
	float bp = 0.0f, by = 0.0f, be = err( 0.0f, 0.0f );
	for ( int p = -179; p <= 179; p++ )
		for ( int y = -180; y < 180; y++ )
			if ( const float e = err( float( p ), float( y ) ); e < be ) {
				be = e;
				bp = float( p );
				by = float( y );
			}
	for ( float step = 0.1f; step >= 1.0e-4f; step *= 0.1f ) {
		const float p0 = bp, y0 = by;
		for ( int i = -10; i <= 10; i++ )
			for ( int j = -10; j <= 10; j++ )
				if ( const float e = err( p0 + i * step, y0 + j * step ); e < be ) {
					be = e;
					bp = p0 + i * step;
					by = y0 + j * step;
				}
	}
	Rot = Vector3( bp, 0.0f, by );
	Matrix m;
	m.fromEuler( deg2rad( bp ), 0.0f, deg2rad( by ) );
	Pos = Vector3() - eye + ( view != ViewWalk ? m.inverted() * Vector3( 0.0f, 0.0f, 2.0f * float( Dist ) ) : Vector3() );
	updateViewpoint();
	update();
	const Vector3 back = viewTransform() * eye;	// the eye must land at the view's origin
	return QStringLiteral( "camera eye %1,%2,%3 rot %4,0,%5 | eye residual %6 rows residual %7" )
		.arg( double( eye[0] ), 0, 'f', 1 ).arg( double( eye[1] ), 0, 'f', 1 ).arg( double( eye[2] ), 0, 'f', 1 )
		.arg( double( bp ), 0, 'f', 4 ).arg( double( by ), 0, 'f', 4 ).arg( double( back.length() ), 0, 'f', 3 )
		.arg( double( std::sqrt( be ) ), 0, 'g', 3 );
}

QString GLView::wwFlyRefocusCheck()
{
	const bool wasFree = freeCamera, wasGrab = flyGrab;
	const Vector3 pos0 = Pos, rot0 = Rot;
	const std::uint64_t kbd0 = kbdState;
	freeCamera = true;	// the member, not setFreeCamera: no keyboard grab, no cursor move, no activation
	flyGrab = false;
	flyResync = false;
	const QPointF c( width() * 0.5, height() * 0.5 );
	auto moveTo = [&]( QPointF p ) {
		QMouseEvent ev( QEvent::MouseMove, p, mapToGlobal( p ), Qt::NoButton, Qt::NoButton, Qt::NoModifier );
		QCoreApplication::sendEvent( this, &ev );
	};
	auto moved = [&]() {
		float d = 0.0f;
		for ( int i = 0; i < 3; i++ )
			d = std::max( { d, std::fabs( Rot[i] - rot0[i] ), std::fabs( Pos[i] - pos0[i] ) } );
		return d;
	};
	auto putBack = [&]() {
		Pos = pos0;
		Rot = rot0;
		mouseRot = Vector3();
	};
	QStringList out;
	bool pass = true;
	moveTo( c + QPointF( 40.0, 0.0 ) );
	const float ctl = moved();
	pass = pass && ctl > 0.0f;
	out << QStringLiteral( "control move %1" ).arg( double( ctl ), 0, 'f', 4 );
	putBack();
	const QPointF corner( 3.0, 3.0 );	// the cursor came back at the window's corner
	for ( int k = 0; k < 3; k++ ) {
		const char * name = k == 0 ? "FocusIn" : k == 1 ? "WindowActivate" : "Enter";
		if ( k == 0 ) {
			QFocusEvent fe( QEvent::FocusIn, Qt::ActiveWindowFocusReason );
			QCoreApplication::sendEvent( this, &fe );
		} else if ( k == 1 ) {
			QEvent ae( QEvent::WindowActivate );
			QCoreApplication::sendEvent( this, &ae );
		} else {
			QEnterEvent ee( c, c, mapToGlobal( c ) );
			QCoreApplication::sendEvent( this, &ee );
		}
		moveTo( corner );
		const float jump = moved();
		putBack();
		moveTo( c + QPointF( 40.0, 0.0 ) );	// the next move looks again
		const float after = moved();
		putBack();
		pass = pass && jump == 0.0f && after > 0.0f;
		out << QStringLiteral( "%1: jump %2 then move %3" ).arg( QLatin1StringView( name ) ).arg( double( jump ), 0, 'f', 4 )
			.arg( double( after ), 0, 'f', 4 );
	}
	// one gears tick after a 5 s stall with W held
	kbdState = 1ULL << Key_MoveForward;
	lastTime = std::chrono::steady_clock::now() - std::chrono::seconds( 5 );
	advanceGears();
	const float step = ( Pos - pos0 ).length();
	const float perSec = cfg.moveSpd * float( scale() ) * freeCamSpeed;
	const float secs = perSec > 0.0f ? step / perSec : 0.0f;
	pass = pass && secs > 0.0f && secs <= 0.1001f;
	out << QStringLiteral( "tick after 5 s: step %1 = %2 s of flight" ).arg( double( step ), 0, 'f', 3 ).arg( double( secs ), 0, 'f', 4 );
	putBack();
	kbdState = kbd0;
	lastTime = std::chrono::steady_clock::now();
	freeCamera = wasFree;
	flyGrab = wasGrab;
	flyResync = false;
	updateViewpoint();
	update();
	return QStringLiteral( "flycheck %1 | %2" ).arg( pass ? QStringLiteral( "PASS" ) : QStringLiteral( "FAIL" ) )
		.arg( out.join( QStringLiteral( " | " ) ) );
}

QImage GLView::grabFramebuffer()
{
	const bool vkWanted = vkPureMode || ( WwVkPresent::viewFbo() != 0 )
		|| ( wwEnv( "WW_VKVIEW" ).trimmed() != "0" && wwEnvInt( "WW_VKVIEW_RED" ) != 1 && wwEnvInt( "WW_VKPRESENT_RED" ) != 1 );
	if ( vkWanted ) {
		if ( !vkPureMode )
			ensureGlInitialized();
		// Wave 150B.2 / 278: render synchronously into the Vulkan view first so fresh camera/scene/size state is captured
		// (in vkPureMode, QOpenGLWidget::isValid() is false because no GL context exists).
		if ( ( vkPureMode || isValid() ) && width() > 0 && height() > 0 )
			WwVkPresent::frame( this, [this]() { paintGL(); }, vkPureMode ? nullptr : glCtx );
		std::vector<std::uint8_t> rgba;
		int w = 0, h = 0;
		std::string why;
		if ( WwVkPresent::readViewFrame( rgba, w, h, why ) && w > 0 && h > 0
			&& rgba.size() >= std::size_t( w ) * std::size_t( h ) * 4 ) {
			WwVkPresent::logGuardNow( "grab" );
			return QImage( rgba.data(), w, h, w * 4, QImage::Format_RGBA8888 ).copy();
		}
		if ( !why.empty() )
			std::fprintf( stderr, "vk view grabFramebuffer fallback to GL: %s\n", why.c_str() );
	}
	if ( vkPureMode || !ensureGlInitialized() || !glCtx || !glCtx->isValid() )
		return QImage();
	const int pw = pixelWidth > 0 ? pixelWidth : std::max( int( devicePixelRatioF() * width() + 0.5 ), 1 );
	const int ph = pixelHeight > 0 ? pixelHeight : std::max( int( devicePixelRatioF() * height() + 0.5 ), 1 );
	auto prvContext = pushGLContext();
	QImage image;
	try {
		QOpenGLFramebufferObjectFormat fboFmt;
		fboFmt.setTextureTarget( GL_TEXTURE_2D );
		fboFmt.setInternalTextureFormat( GL_RGBA8 );
		fboFmt.setMipmap( false );
		fboFmt.setAttachment( QOpenGLFramebufferObject::CombinedDepthStencil );
		fboFmt.setSamples( glCtx->format().samples() );
		QOpenGLFramebufferObject fbo( pw, ph, fboFmt );
		if ( fbo.isValid() && fbo.bind() ) {
			paintGL();
			fbo.release();
			image = fbo.toImage();
		}
	} catch ( std::exception & ) {
		image = QImage();
	}
	popGLContext( prvContext );
	return image;
}

QImage GLView::grabSupersampled( int shift )
{
	shift = qBound( 0, shift, 3 );
	if ( shift == 0 || vkPureMode )
		return grabFramebuffer();

	const int w = width();
	const int h = height();
	const double p = devicePixelRatioF();

	auto prvContext = pushGLContext();
	resizeGL( int( p * ( w << shift ) + 0.5 ), int( p * ( h << shift ) + 0.5 ) );

	const QSize fboSize( getSizeInPixels() );
	QImage image;
	const Color4 & background = cfg.background;
	try {
		QOpenGLFramebufferObjectFormat fboFmt;
		fboFmt.setTextureTarget( GL_TEXTURE_2D );
		fboFmt.setInternalTextureFormat( GL_SRGB8_ALPHA8 );
		fboFmt.setMipmap( false );
		fboFmt.setAttachment( QOpenGLFramebufferObject::Attachment::Depth );
		// Fewer MSAA samples the larger the target, exactly as saveImage does:
		// the sample count multiplies an already multiplied buffer.
		fboFmt.setSamples( 16 >> shift );

		QOpenGLFramebufferObject fbo( fboSize.width(), fboSize.height(), fboFmt );
		fbo.bind();
		paintGL();
		fbo.release();
		image = fbo.toImage();
	} catch ( std::exception & ) {
		image = QImage();
	}

	glClearColor( background.red(), background.green(), background.blue(), background.alpha() );
	resizeGL( int( p * w + 0.5 ), int( p * h + 0.5 ) );
	popGLContext( prvContext );
	return image;
}

// TODO: Separate widget
void GLView::saveImage()
{
	auto dlg = new QDialog( qApp->activeWindow() );
	QGridLayout * lay = new QGridLayout( dlg );
	// "Save Screenshot", not "Save View": View > Save View is another command (it stores the camera)
	dlg->setWindowTitle( tr( "Save Screenshot" ) );
	dlg->setLayout( lay );
	dlg->setMinimumWidth( 400 );

	// Save file format, quality and default screenshot path
	int imgFormat, jpegQuality, ss;
	QString imgPath;
	{
		QSettings settings;
		jpegQuality = settings.value( "JPEG/Quality", 90 ).toInt();
		imgFormat = settings.value( "Screenshot/Format", 0 ).toInt();
		imgFormat = std::clamp< int >( imgFormat, 0, 4 );
		imgPath = settings.value( "Screenshot/Folder", "screenshots" ).toString();
		ss = settings.value( "Screenshot/Size", 0 ).toInt();
		ss = std::clamp< int >( ss, 0, 3 );
	}

	QString date = QDateTime::currentDateTime().toString( "yyyyMMdd_HH-mm-ss" );
	QString name = model->getFilename();

	QString nifFolder = model->getFolder();
	static const char *	screenshotImgFormats[5] = {
		".jpg", ".png", ".webp", ".bmp", ".dds"
	};
	QString filename = name + (!name.isEmpty() ? "_" : "") + date + screenshotImgFormats[imgFormat];

	// Default: NifSkope directory
	QString nifskopePath = "screenshots/" + filename;
	// Absolute: NIF directory
	QString nifPath = nifFolder + (!nifFolder.isEmpty() ? "/" : "") + filename;

	FileSelector * file = new FileSelector( FileSelector::SaveFile, tr( "File" ), QBoxLayout::LeftToRight );
	file->setParent( dlg );
	file->setFilter( { "Images (*.jpg *.png *.webp *.bmp *.dds)", "JPEG (*.jpg)", "PNG (*.png)", "WebP (*.webp)", "BMP (*.bmp)", "DDS (*.dds)" } );
	file->setFile( imgPath + "/" + filename  );
	lay->addWidget( file, 0, 0, 1, -1 );

	QPushButton * nifskopeDir = new QPushButton( tr( "NifSkope Directory" ), dlg );
	nifskopeDir->setToolTip( tr( "Save to NifSkope screenshots directory" ) );

	QPushButton * niffileDir = new QPushButton( tr( "NIF Directory" ), dlg );
	niffileDir->setDisabled( nifFolder.isEmpty() );
	niffileDir->setToolTip( tr( "Save to NIF file directory" ) );

	lay->addWidget( nifskopeDir, 1, 0, 1, 1 );
	lay->addWidget( niffileDir, 1, 1, 1, 1 );

	QHBoxLayout * pixBox = new QHBoxLayout;
	pixBox->setAlignment( Qt::AlignRight );
	QSpinBox * pixQuality = new QSpinBox( dlg );
	pixQuality->setRange( -1, 100 );
	pixQuality->setSingleStep( 10 );
	pixQuality->setValue( jpegQuality );
	pixQuality->setSpecialValueText( tr( "Auto" ) );
	// the house scrub field, 80 px (its gutters need 64 at install), not a bare box with native arrows
	pixQuality->setFixedWidth( 80 );
	wwMakeScrubField( pixQuality );
	pixBox->addWidget( new QLabel( tr( "JPEG Quality" ), dlg ) );
	pixBox->addWidget( pixQuality );
	lay->addLayout( pixBox, 1, 2, Qt::AlignRight );


	// Get max viewport size for platform
	GLint	dims[2] = { 16384, 16384 };
	if ( !vkPureMode && glCtx )
		glGetIntegerv( GL_MAX_VIEWPORT_DIMS, dims );

	// Disable any of these that would exceed the max viewport size of the platform
	int	w = width();
	int	h = height();
	double	p = devicePixelRatioF();
	QRadioButton *	btnSS[4];
	for ( int i = 0; i < 4; i++ ) {
		QRadioButton* &	b = btnSS[i];
		b = new QRadioButton( ( i < 2 ? ( i == 0 ? "1x" : "2x" ) : ( i == 2 ? "4x" : "8x" ) ), dlg );
		b->setCheckable( true );
		if ( i > 0 ) {
			int	wp = int( p * ( w << i ) + 0.5 );
			int	hp = int( p * ( h << i ) + 0.5 );
			bool isDisabled = ( wp > dims[0] || hp > dims[1] );
			b->setDisabled( isDisabled );
			if ( isDisabled )
				ss = std::min< int >( ss, i - 1 );
		}
	}
	btnSS[ss]->setChecked( true );


	auto grpBox = new QGroupBox( tr( "Image Size" ), dlg );
	auto grpBoxLayout = new QHBoxLayout;
	grpBoxLayout->addWidget( btnSS[0] );
	grpBoxLayout->addWidget( btnSS[1] );
	grpBoxLayout->addWidget( btnSS[2] );
	grpBoxLayout->addWidget( btnSS[3] );
	grpBoxLayout->addWidget( new QLabel( "<b>Caution:</b><br/> 4x and 8x may be memory intensive.", dlg ) );
	grpBoxLayout->addStretch( 1 );
	grpBox->setLayout( grpBoxLayout );

	auto grpSize = new QButtonGroup( dlg );
	grpSize->addButton( btnSS[0], 0 );
	grpSize->addButton( btnSS[1], 1 );
	grpSize->addButton( btnSS[2], 2 );
	grpSize->addButton( btnSS[3], 3 );

	grpSize->setExclusive( true );

	lay->addWidget( grpBox, 2, 0, 1, -1 );


	QHBoxLayout * hBox = new QHBoxLayout;
	QPushButton * btnOk = new QPushButton( tr( "Save" ), dlg );
	QPushButton * btnCancel = new QPushButton( tr( "Cancel" ), dlg );
	hBox->addWidget( btnOk );
	hBox->addWidget( btnCancel );
	lay->addLayout( hBox, 3, 0, 1, -1 );

	// Set FileSelector to NifSkope dir (relative)
	connect( nifskopeDir, &QPushButton::clicked, [=]()
		{
			file->setText( nifskopePath );
			file->setFile( nifskopePath );
		}
	);
	// Set FileSelector to NIF File dir (absolute)
	connect( niffileDir, &QPushButton::clicked, [=]()
		{
			file->setText( nifPath );
			file->setFile( nifPath );
		}
	);

	// Validate on OK
	connect( btnOk, &QPushButton::clicked, [&]()
		{
			imgPath = file->file();
			for ( imgFormat = int( sizeof( screenshotImgFormats ) / sizeof( char * ) ); --imgFormat > 0; ) {
				if ( imgPath.endsWith( screenshotImgFormats[imgFormat], Qt::CaseInsensitive ) )
					break;
			}
#ifdef Q_OS_WIN32
			imgPath.replace( QChar('\\'), QChar('/') );
#endif
			imgPath.truncate( imgPath.lastIndexOf( QChar('/') ) );

			// Supersampling
			ss = grpSize->checkedId();

			// Save JPEG Quality and other settings
			QSettings settings;
			settings.setValue( "JPEG/Quality", pixQuality->value() );
			settings.setValue( "Screenshot/Format", imgFormat );
			if ( !imgPath.isEmpty() )
				settings.setValue( "Screenshot/Folder", imgPath );
			settings.setValue( "Screenshot/Size", ss );

			auto	prvContext = pushGLContext();

			// Resize viewport for supersampling
			if ( ss > 0 )
				resizeGL( int( p * ( w << ss ) + 0.5 ), int( p * ( h << ss ) + 0.5 ) );

			QSize	fboSize( getSizeInPixels() );
			auto	savedSceneOptions = scene->options;
			bool	haveAlpha = ( imgFormat == 1 || imgFormat == 4 );	// PNG or DDS
			std::string	err;

			QImage	rgbImg;
			const Color4 & c = cfg.background;
			if ( vkPureMode ) {
				if ( haveAlpha )
					scene->options = savedSceneOptions & ~( Scene::ShowAxes | Scene::ShowGrid );
				rgbImg = grabFramebuffer();
				scene->options = savedSceneOptions;
			} else {
			try {
				QOpenGLFramebufferObjectFormat fboFmt;
				fboFmt.setTextureTarget( GL_TEXTURE_2D );
				fboFmt.setInternalTextureFormat( GL_SRGB8_ALPHA8 );
				fboFmt.setMipmap( false );
				fboFmt.setAttachment( QOpenGLFramebufferObject::Attachment::Depth );
				fboFmt.setSamples( 16 >> ss );

				QOpenGLFramebufferObject fbo( fboSize.width(), fboSize.height(), fboFmt );
				fbo.bind();

				if ( haveAlpha ) {
					glClearColor( c.red(), c.green(), c.blue(), 0.0f );
					scene->options = savedSceneOptions & ~( Scene::ShowAxes | Scene::ShowGrid );
				}
				paintGL();

				fbo.release();

				rgbImg = fbo.toImage();
			} catch ( std::exception & e ) {
				err = e.what();
			}

			// Restore settings and return viewport to original size
			scene->options = savedSceneOptions;
			glClearColor( c.red(), c.green(), c.blue(), c.alpha() );
			if ( ss > 0 )
				resizeGL( int( p * w + 0.5 ), int( p * h + 0.5 ) );
			}

			popGLContext( prvContext );

			if ( !err.empty() ) {
				QMessageBox::critical( nullptr, "NifSkope error", QString::fromStdString( err ) );
				return;
			}

			rgbImg.reinterpretAsFormat( !haveAlpha ? QImage::Format_RGB32 : QImage::Format_ARGB32 );
			int	imgWidth = rgbImg.bytesPerLine() >> 2;
			int	imgHeight = rgbImg.height();

			try {
				if ( imgFormat != 4 ) {
					QImageWriter writer( file->file() );

					// Set Compression for formats that can use it
					writer.setCompression( 1 );

					// Handle JPEG/WebP Quality
					writer.setFormat( screenshotImgFormats[imgFormat] + 1 );
					int	q = pixQuality->value();
					if ( q < 0 )
						q = 75;
					switch ( imgFormat ) {
					case 0:	// JPEG
						writer.setQuality( 50 + q / 2 );
						writer.setOptimizedWrite( true );
						writer.setProgressiveScanWrite( true );
						break;
					case 1:	// PNG
						writer.setCompression( q );
						break;
					case 2:	// WebP
						writer.setQuality( 50 + q / 2 );
						break;
					}

					if ( !writer.write( rgbImg ) )
						throw NifSkopeError( "%s", writer.errorString().toStdString().c_str() );

				} else {	// DDS
					DDSOutputFile	writer( file->file().toStdString().c_str(), imgWidth, imgHeight,
											DDSInputFile::pixelFormatRGBA32 );
					// TODO: portable handling of byte order
					writer.writeData( rgbImg.constBits(), size_t( rgbImg.sizeInBytes() ) );
				}

				dlg->accept();

			} catch ( std::exception & e ) {
				QMessageBox::critical( nullptr, "NifSkope error", tr( "Could not save %1: %2" ).arg( file->file() ).arg( e.what() ) );
			}
		}
	);
	connect( btnCancel, &QPushButton::clicked, dlg, &QDialog::reject );

	if ( dlg->exec() != QDialog::Accepted ) {
		return;
	}
}


/*
 * QWidget Event Handlers
 */

void GLView::contextMenuEvent( QContextMenuEvent * e )
{
	// the secondary button is the pin here, so it must not also open a menu over
	// the thing that was just pinned
	if ( physicsPreview.active() ) {
		e->accept();
		return;
	}
	// the secondary button is the pin in Physics Sim, so it must not also open
	// a menu over the thing that was just pinned
	if ( physicsPreview.active() ) {
		e->accept();
		return;
	}
	// The viewport has no context menu. Mouse clicks are interpreted in
	// mouseReleaseEvent (select vs place-gizmo, swappable buttons); the
	// keyboard menu key opens the W quick menu.
	if ( e->reason() == QContextMenuEvent::Keyboard ) {
		mouseButtonState = 0;
		showSpecialsMenu();
	}
	e->accept();
}

void GLView::dragEnterEvent( QDragEnterEvent * e )
{
	// Intercept NIF files
	draggedNifs.clear();
	if ( e->mimeData()->hasUrls() ) {
		QList<QUrl> urls = e->mimeData()->urls();
		for ( auto url : urls ) {
			if ( url.scheme() == "file" ) {
				QString fn = url.toLocalFile();
				QFileInfo finfo( fn );
				// Every extension the Open dialog accepts, from the same table it builds its filter from.
				if ( finfo.exists() && finfo.isFile()
					&& NifSkope::fileExtensions().contains( finfo.suffix(),
						Qt::CaseInsensitive ) ) {
					draggedNifs << finfo.absoluteFilePath();
				}
			}
		}

		if ( !draggedNifs.isEmpty() ) {
			e->accept();
			return;
		}
	}

	auto md = e->mimeData();
	if ( md && md->hasUrls() && md->urls().count() == 1 ) {
		QUrl url = md->urls().first();

		if ( url.scheme() == "file" ) {
			QString fn = url.toLocalFile();

			if ( textures->canLoad( fn ) ) {
				fnDragTex = textures->stripPath( fn, model->getFolder() );
				e->accept();
				return;
			}
		}
	}

	e->ignore();
}

void GLView::dragLeaveEvent( QDragLeaveEvent * e )
{
	if ( !draggedNifs.isEmpty() ) {
		draggedNifs.clear();
		e->ignore();
		return;
	}

	if ( iDragTarget.isValid() ) {
		model->set<QString>( iDragTarget, fnDragTexOrg );
		iDragTarget = QModelIndex();
		fnDragTex = fnDragTexOrg = QString();
	}
}

void GLView::dragMoveEvent( QDragMoveEvent * e )
{
	if ( !draggedNifs.isEmpty() ) {
		e->accept();
		return;
	}

	if ( iDragTarget.isValid() ) {
		model->set<QString>( iDragTarget, fnDragTexOrg );
		iDragTarget  = QModelIndex();
		fnDragTexOrg = QString();
	}

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
	QModelIndex iObj = model->getBlockIndex( indexAt( e->posF() ), "NiAVObject" );
#else
	QModelIndex iObj = model->getBlockIndex( indexAt( e->position() ), "NiAVObject" );
#endif

	if ( iObj.isValid() ) {
		for ( const auto l : model->getChildLinks( model->getBlockNumber( iObj ) ) ) {
			QModelIndex iTxt = model->getBlockIndex( l, "NiTexturingProperty" );

			if ( iTxt.isValid() ) {
				QModelIndex iSrc = model->getBlockIndex( model->getLink( iTxt, "Base Texture/Source" ), "NiSourceTexture" );

				if ( iSrc.isValid() ) {
					iDragTarget = model->getIndex( iSrc, "File Name" );

					if ( iDragTarget.isValid() ) {
						fnDragTexOrg = model->get<QString>( iDragTarget );
						model->set<QString>( iDragTarget, fnDragTex );
						e->accept();
						return;
					}
				}
			}
		}
	}

	e->ignore();
}

void GLView::dropEvent( QDropEvent * e )
{
	if ( !draggedNifs.isEmpty() ) {
		auto ns = qobject_cast<NifSkope *>( graphicsView->parent() );
		if ( ns ) {
			const QStringList files = draggedNifs;
			const QPoint at = QCursor::pos();
			// Never enter a second modal loop while Qt is still unwinding the
			// platform drag. The application-level route follows the same rule.
			QTimer::singleShot( 0, ns,
				[ns, files, at]() { ns->showExternalNifDropMenu( files, at ); } );
		}

		draggedNifs.clear();
		e->accept();
		return;
	}

	iDragTarget = QModelIndex();
	fnDragTex = fnDragTexOrg = QString();
	e->accept();
}

void GLView::focusOutEvent( QFocusEvent * )
{
	// the free camera holds a keyboard grab, so key events keep arriving even
	// without focus; zeroing the held WASD keys here would stop flight dead
	// whenever a tooltip or dock update steals focus for a moment
	if ( freeCamera )
		return;
	kbdState = 0;
	mouseButtonState = 0;
}

/* focus, activation or
 * the cursor leaving/entering makes the next free-camera move a re-centre, never a look (src/wwflyfix.h; the old way is
 * the red twin REDTWIN=FLYFIX=refocus of tests/flyfix since REDRETIRE2) */
bool GLView::event( QEvent * e )
{
	switch ( e->type() ) {
	case QEvent::FocusOut:
	case QEvent::WindowDeactivate:
		flyResync = true;
		mouseRot = Vector3();
		updateFlyClipCursor( false );
		break;
	case QEvent::FocusIn:
	case QEvent::WindowActivate:
		flyResync = true;
		mouseRot = Vector3();
		if ( freeCamera && flyGrab && flyRawInput )
			updateFlyClipCursor( true );
		break;
	case QEvent::Enter:
	case QEvent::Leave:
		flyResync = true;
		mouseRot = Vector3();
		break;
	case QEvent::Move:
		if ( freeCamera && flyGrab && flyClipped )
			updateFlyClipCursor( true );
		break;
	case QEvent::UpdateRequest:
		// Wave 150C: Vulkan flip-model swapchain (pure-Vulkan native or GL-interop hybrid), with GL SwapBuffers fallback
		paintFrameNow();
		return true;
	default:
		break;
	}
	return QWindow::event( e );
}

bool GLView::viewportClaimsKey( int n ) const
{
	switch ( n ) {
	case Qt::Key_Space:
		// the sim's own transport -- Space pauses, Period steps a frame
		return physicsPreview.active();
	case Qt::Key_Q:
		// camera down while flying, which is the only time the letter is navigation
		return freeCamera || view == ViewWalk;
	default:
		return false;
	}
}

//! Which navigation action a keystroke is, if any:
//! Through the ShortcutRegistry, so every one of these is rebindable from Options ▸ Shortcuts like the
//! forty-odd operators already there.
int GLView::convertKeyCode( int n, Qt::KeyboardModifiers mods, bool anyModifiers ) const
{
	const auto & keys = ShortcutRegistry::get();
	/* \a anyModifiers is the key-RELEASE case, and it is not a shortcut.
	 *
	 * These bindings latch a bit in kbdState on press and clear it on release.
	 * Once one can be rebound to a combination, the release can arrive with the
	 * modifier already gone — let go of Shift before Up and an exact match never
	 * fires, the bit is never cleared, and the view rotates by itself until
	 * something else happens to clear it. So a release matches on the key alone.
	 */
	auto bound = [&]( const char * id ) {
		if ( !anyModifiers )
			return keys.matches( QLatin1String( id ), n, mods );
		const QKeySequence ks = keys.seq( QLatin1String( id ) );
		return ks.count() > 0 && ks[0].key() == n;
	};
	static const struct { const char * id; int action; } navigation[] = {
		{ "viewport.nav.rotate_up",    Key_RotateUp },
		{ "viewport.nav.rotate_down",  Key_RotateDown },
		{ "viewport.nav.rotate_left",  Key_RotateLeft },
		{ "viewport.nav.rotate_right", Key_RotateRight },
		{ "viewport.nav.zoom_in",      Key_ZoomIn },
		{ "viewport.nav.zoom_out",     Key_ZoomOut },
	};
	// Two passes per table: exact key+modifier first, then -- press only, with Shift down -- the same table
	// with the Shift bit stripped.
	auto matchTable = [&]( const auto & table ) -> int {
		for ( const auto & row : table )
			if ( bound( row.id ) )
				return row.action;
		if ( !anyModifiers && ( mods & Qt::ShiftModifier ) ) {
			for ( const auto & row : table )
				if ( keys.matches( QLatin1String( row.id ), n, mods & ~Qt::ShiftModifier ) )
					return row.action;
		}
		return -1;
	};
	if ( int action = matchTable( navigation ); action >= 0 )
		return action;

	/* Keyboard camera movement only in free camera / walk mode, so the letters
	 * stay free for the Blender-style transform shortcuts everywhere else.
	 */
	if ( freeCamera || view == ViewWalk ) {
		static const struct { const char * id; int action; } flying[] = {
			{ "viewport.nav.move_left",    Key_MoveLeft },
			{ "viewport.nav.move_right",   Key_MoveRight },
			{ "viewport.nav.move_forward", Key_MoveForward },
			{ "viewport.nav.move_back",    Key_MoveBack },
			{ "viewport.nav.move_down",    Key_MoveDown },
			{ "viewport.nav.move_up",      Key_MoveUp },
		};
		if ( int action = matchTable( flying ); action >= 0 )
			return action;
	}

	// Not registered, and deliberately.
	switch ( n ) {
	case Qt::Key_M:
		return Key_Update;
	case Qt::Key_Space:
		return Key_MoveCam;
	case Qt::Key_Shift:
		return Key_Shift;
	case Qt::Key_J:
		return Key_RotateXY;
	case Qt::Key_K:
		return Key_RotateZ;
	case Qt::Key_I:
		return Key_Scale;
	case Qt::Key_O:
		return Key_TranslateXY;
	}
	return -1;
}

bool GLView::flyOwnsShortcuts() const
{
	return freeCamera && !cellEditArmRed();
}

void GLView::flyKeySwallowed( int key, int modifiers )
{
	switch ( key ) {
	case Qt::Key_Shift: case Qt::Key_Control: case Qt::Key_Alt: case Qt::Key_Meta: case Qt::Key_AltGr:
	case Qt::Key_CapsLock: case Qt::Key_NumLock: case Qt::Key_unknown: case 0:
		return;	// a modifier on its own is no shortcut
	default:
		break;
	}
	static QSet<quint64> seen;
	const quint64 id = ( quint64( quint32( modifiers ) ) << 32 ) | quint32( key );
	if ( seen.contains( id ) )
		return;
	seen.insert( id );
	const int mods = modifiers & int( Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier );
	std::fprintf( stderr, "fly keys: %s swallowed (free camera on: only move / look / zoom keys, Shift, F11 and the exit keys Shift+F / Esc work)\n",
		qPrintable( QKeySequence( key | mods ).toString( QKeySequence::PortableText ) ) );
}

void GLView::keyPressEvent( QKeyEvent * event )
{
	// lane AIRPERF1 r3 (bungo 11-11: "no other shortcuts are toggled if I am in the free cam mode"): the free camera's
	// lockout is the FIRST thing here now; before, the place mode, the physics sim, the paint modes and the modal
	// tools all read the key ahead of it. Red WW_FLYKEYS_RED=1 = the old order.
	if ( flyOwnsShortcuts() ) {
		if ( ShortcutRegistry::get().matches( "viewport.free_camera", event->key(), event->modifiers() )
			|| event->key() == Qt::Key_Escape ) {
			setFreeCamera( false );
			event->accept();
			return;
		}
		const int fk = convertKeyCode( event->key(), event->modifiers() );
		const bool cameraKey = fk == Key_Shift
			|| fk == Key_MoveLeft || fk == Key_MoveRight || fk == Key_MoveForward || fk == Key_MoveBack
			|| fk == Key_MoveDown || fk == Key_MoveUp
			|| fk == Key_RotateUp || fk == Key_RotateDown || fk == Key_RotateLeft || fk == Key_RotateRight
			|| fk == Key_ZoomIn || fk == Key_ZoomOut;
		if ( cameraKey )
			kbdState = kbdState | ( 1ULL << fk );
		else
			flyKeySwallowed( event->key(), int( event->modifiers() ) );
		event->accept();
		return;
	}
	// lane AIRPERF1 r3: this runs ahead of the free camera's key lockout, so it is told which camera owns WASD
	if ( cellEditKey( this, event->key(), int( event->modifiers() ),
			freeCamera ? 1 : ( view == ViewWalk ? 2 : 0 ), event->isAutoRepeat() ) ) {	// Shift+A, the place mode's keys
		event->accept();
		return;
	}
	// Physics Sim owns Space, R and Escape while it is running, ahead of every other binding: they are the
	// whole control surface of the mode.
	if ( !gizmoMode && !elemTransform && physicsKeyPress( event ) ) {
		event->accept();
		return;
	}
	const Qt::KeyboardModifiers mods = event->modifiers();
	// rebindable shortcuts: exact key+modifier matching against the registry
	const auto & shortcuts = ShortcutRegistry::get();
	if ( segmentPaintMode && shortcuts.matches( "viewport.toggle_edit_mode", event->key(), mods ) ) {
		setSegmentPaintMode( false );
		return;
	}
	if ( segmentPaintMode && event->key() == Qt::Key_Escape
		&& !boxSelecting && !circleSelecting ) {
		setSegmentPaintMode( false );
		return;
	}
	if ( vertexPaintMode && shortcuts.matches( "viewport.toggle_edit_mode", event->key(), mods ) ) {
		setVertexPaintMode( false );
		return;
	}
	if ( vertexPaintMode && event->key() == Qt::Key_Escape
		&& !boxSelecting && !circleSelecting ) {
		setVertexPaintMode( false );
		return;
	}
	if ( riggingWeightPaintMode && shortcuts.matches( "viewport.toggle_edit_mode", event->key(), mods ) ) {
		setRiggingWeightPaintMode( false );
		return;
	}
	if ( riggingWeightPaintMode && shortcuts.matches( "viewport.paint_fill", event->key(), mods ) ) {
		if ( !event->isAutoRepeat() )
			fillRiggingWeightSelection();
		return;
	}
	if ( segmentPaintMode && shortcuts.matches( "viewport.paint_fill", event->key(), mods ) ) {
		if ( !event->isAutoRepeat() )
			fillSegmentPaintSelection();
		return;
	}
	if ( riggingWeightPaintMode && event->key() == Qt::Key_Escape
		&& !boxSelecting && !circleSelecting ) {
		setRiggingWeightPaintMode( false );
		return;
	}
	// loop cut is modal: Esc cancels, Enter confirms, digits/+/- set the cut
	// count, other keys stay inert
	if ( loopCutActive ) {
		if ( event->key() == Qt::Key_Escape )
			cancelLoopCut();
		else if ( event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter )
			loopCutConfirmRing();
		else
			loopCutModalKey( event->key() );
		return;
	}

	// the knife is modal: Enter applies, Esc cancels, Z toggles cut-through,
	// other keys stay inert
	if ( knifeActive ) {
		if ( event->key() == Qt::Key_Escape )
			cancelKnife();
		else if ( event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter )
			knifeApply();
		else if ( event->key() == Qt::Key_Z )
			knifeToggleCutThrough();
		return;
	}

	// Escape disarms an armed / in-progress box select (Blender)
	if ( boxSelecting && event->key() == Qt::Key_Escape ) {
		boxSelecting = false;
		boxSelectDrag = false;
		unsetCursor();
		emit gizmoStatus( tr( "Box select cancelled" ) );
		update();
		return;
	}

	// Escape exits the circle-select brush
	if ( circleSelecting && event->key() == Qt::Key_Escape ) {
		circleSelecting = false;
		circlePainting = false;
		circleErasing = false;
		unsetCursor();
		emit gizmoStatus( QString() );
		update();
		return;
	}

	// modal transform gizmo
	if ( gizmoMode ) {
		// Blender: G/R/S during a gesture switches the transform mode,
		// resetting to the original values first; R while already rotating
		// toggles trackball rotation (Blender R,R)
		int nm = 0;
		if ( shortcuts.matches( "viewport.transform.move", event->key(), mods ) )
			nm = 1;
		else if ( shortcuts.matches( "viewport.transform.rotate", event->key(), mods ) )
			nm = 2;
		else if ( shortcuts.matches( "viewport.transform.scale", event->key(), mods ) )
			nm = 3;
		if ( nm ) {
			if ( nm != gizmoMode ) {
				bool wasElem = elemTransform;
				gizmoEnd( false );
				if ( wasElem )
					gizmoBeginElement( nm );
				else
					gizmoBegin( nm );
			} else if ( nm == 2 && !elemTransform ) {
				gizmoTrackball = !gizmoTrackball;
				gizmoAxis = 0;
				gizmoUpdate( mapFromGlobal( QCursor::pos() ), event->modifiers() );
			}
			return;
		}
		switch ( event->key() ) {
		case Qt::Key_X:
		case Qt::Key_Y:
		case Qt::Key_Z: {
			int ax = ( event->key() == Qt::Key_X ) ? 1 : ( event->key() == Qt::Key_Y ? 2 : 3 );
			if ( elemTransform ) {
				// element transforms: plain axis toggle in the global frame
				gizmoAxis = ( gizmoAxis == ax ) ? 0 : ax;
			} else if ( ( event->modifiers() & Qt::ShiftModifier ) && gizmoMode == 1 ) {
				// Shift+X/Y/Z: move in the plane excluding this axis (toggle)
				gizmoPlane = ( gizmoPlane == ax ) ? 0 : ax;
				gizmoAxis = 0;
				gizmoAxisLocal = false;
				gizmoBasisM = gizmoBasisOrig;
			} else if ( gizmoAxis == ax && !gizmoAxisLocal ) {
				// second tap: constrain to the node's LOCAL axis (Blender X,X)
				gizmoAxisLocal = true;
				gizmoBasisM = gizmoParentRot * gizmoOrigRot;
				gizmoPlane = 0;
			} else if ( gizmoAxis == ax && gizmoAxisLocal ) {
				// third tap: clear the constraint
				gizmoAxis = 0;
				gizmoAxisLocal = false;
				gizmoBasisM = gizmoBasisOrig;
			} else {
				gizmoAxis = ax;
				gizmoAxisLocal = false;
				gizmoPlane = 0;
				gizmoTrackball = false;
				gizmoBasisM = gizmoBasisOrig;
			}
			gizmoUpdate( mapFromGlobal( QCursor::pos() ), event->modifiers() );
			return;
		}
		case Qt::Key_Escape:
			gizmoEnd( false );
			return;
		case Qt::Key_Return:
		case Qt::Key_Enter:
			gizmoEnd( true );
			return;
		case Qt::Key_Tab:
			// next component for unconstrained moves (Blender: G 10 Tab 5 Tab 0)
			if ( gizmoMode == 1 && gizmoAxis == 0 ) {
				gizmoNumCur = ( gizmoNumCur + 1 ) % 3;
				gizmoUpdate( mapFromGlobal( QCursor::pos() ), event->modifiers() );
			}
			return;
		case Qt::Key_Backspace:
			if ( gizmoNumCur < gizmoNum.size() && !gizmoNum[gizmoNumCur].isEmpty() )
				gizmoNum[gizmoNumCur].chop( 1 );
			gizmoUpdate( mapFromGlobal( QCursor::pos() ), event->modifiers() );
			return;
		case Qt::Key_Minus:
			// Blender behavior: minus toggles the sign of the current entry
			if ( gizmoNumCur < gizmoNum.size() ) {
				QString & s = gizmoNum[gizmoNumCur];
				if ( s.startsWith( QLatin1Char( '-' ) ) )
					s.remove( 0, 1 );
				else
					s.prepend( QLatin1Char( '-' ) );
				gizmoUpdate( mapFromGlobal( QCursor::pos() ), event->modifiers() );
			}
			return;
		default:
			// Use the produced text as well as Qt's key code.  In particular,
			// keypad decimal keys and non-English keyboard layouts do not always
			// arrive as Key_Period/Key_Comma even though they type '.' or ','.
			QChar c;
			if ( event->key() >= Qt::Key_0 && event->key() <= Qt::Key_9 )
				c = QChar( ushort( '0' + ( event->key() - Qt::Key_0 ) ) );
			else if ( event->key() == Qt::Key_Period || event->key() == Qt::Key_Comma )
				c = QLatin1Char( '.' );
			else if ( !event->text().isEmpty() ) {
				const QChar typed = event->text().at( 0 );
				if ( typed.isDigit() )
					c = typed;
				else if ( typed == QLatin1Char( '.' ) || typed == QLatin1Char( ',' ) )
					c = QLatin1Char( '.' );
			}

			if ( !c.isNull() && gizmoNumCur < gizmoNum.size() ) {
				QString & s = gizmoNum[gizmoNumCur];
				if ( c != QLatin1Char( '.' ) || !s.contains( QLatin1Char( '.' ) ) )
					s.append( c );
				gizmoUpdate( mapFromGlobal( QCursor::pos() ), event->modifiers() );
			}
			return;
		}
	}

	// Free camera (Blender fly): only WASD/Q/E + Shift move; everything else is
	// locked out until you exit with Shift+F / Esc
	if ( freeCamera ) {
		if ( shortcuts.matches( "viewport.free_camera", event->key(), mods )
			|| event->key() == Qt::Key_Escape ) {
			setFreeCamera( false );
			return;
		}
		int fk = convertKeyCode( event->key(), event->modifiers() );
		if ( fk >= 0 )
			kbdState = kbdState | ( 1ULL << fk );
		return;
	}

	// swap which mouse button selects vs places the gizmo (unbound by default;
	// also settable from the Shortcuts settings page)
	if ( shortcuts.matches( "viewport.swap_mouse_select", event->key(), mods ) ) {
		setSelectWithRightMouse( !selectWithRightMouse );
		QSettings().setValue( "Shortcuts/MouseSelect",
			selectWithRightMouse ? QLatin1String( "right" ) : QLatin1String( "left" ) );
		emit gizmoStatus( selectWithRightMouse
			? tr( "Select with RIGHT mouse - LEFT places the gizmo" )
			: tr( "Select with LEFT mouse - RIGHT places the gizmo" ) );
		return;
	}

	// Tab toggles Blender-style Object / Edit mode (needs a mesh selected)
	if ( shortcuts.matches( "viewport.toggle_edit_mode", event->key(), mods ) ) {
		setEditMode( !editMode );
		return;
	}

	// Blender hierarchy shortcuts in object mode.
	if ( !editMode && shortcuts.matches( "viewport.parent_set", event->key(), mods ) ) {
		showParentMenu();
		return;
	}
	if ( !editMode && shortcuts.matches( "viewport.parent_clear", event->key(), mods ) ) {
		showClearParentMenu();
		return;
	}

	// edit-mode select-linked and linked flat faces
	if ( editMode ) {
		if ( shortcuts.matches( "viewport.select.linked", event->key(), mods ) ) {
			selectLinked( false );
			return;
		}
		if ( shortcuts.matches( "viewport.select.linked_angle", event->key(), mods ) ) {
			// Blender "Select Linked Flat Faces": grow across faces within the
			// sharpness angle; the redo panel lets you tweak the angle afterwards
			selectLinked( true, ( lastOpKind == 2 ) ? lastOpParam : 30.0f );
			return;
		}
		// Separate menu (Blender)
		if ( !riggingWeightPaintMode && !vertexPaintMode && !segmentPaintMode
			&& shortcuts.matches( "viewport.separate", event->key(), mods ) ) {
			showSeparateMenu();
			return;
		}
	}

	// duplicate the selection and start a move (object + edit mode)
	if ( !riggingWeightPaintMode && !vertexPaintMode && !segmentPaintMode
		&& shortcuts.matches( "viewport.duplicate", event->key(), mods ) && model ) {
		// lane AIRPERF1 r3: in the walk view Shift+D is a fast "move right", never a duplicate
		if ( view != ViewWalk || cellEditArmRed() ) {
			duplicateSelection();
			return;
		}
		if ( !event->isAutoRepeat() )
			std::fprintf( stderr, "place arm: Shift+D duplicate swallowed (the camera owns the keys: camera=walk repeat=0)\n" );
	}

	// join the selected compatible meshes into the active one (object)
	if ( shortcuts.matches( "viewport.join", event->key(), mods ) && !editMode && model ) {
		joinSelectedObjects();
		return;
	}

	// decimate the selection, then scrub the ratio in the redo panel
	if ( shortcuts.matches( "viewport.decimate", event->key(), mods ) && !editMode && model ) {
		decimateSelectedObjects( 0.5f );
		return;
	}

	// Shift+Ctrl+Alt+C (Set Origin) is a window-level QAction in nifskope_ui.cpp

	// hide the selection / reveal everything: nodes in object mode,
	// picked vertices/edges/faces in edit mode (Blender H / Alt+H)
	if ( shortcuts.matches( "viewport.unhide_all", event->key(), mods ) ) {
		if ( editMode )
			unhideAllElements();
		else
			unhideAll();
		return;
	}
	if ( shortcuts.matches( "viewport.hide", event->key(), mods ) ) {
		if ( editMode )
			hideSelectedElements();
		else
			hideSelected();
		return;
	}

	if ( view != ViewWalk ) {
		// snap pie (object and edit mode, Blender Shift+S) - must beat the
		// plain S scale shortcut
		if ( !riggingWeightPaintMode && !vertexPaintMode && !segmentPaintMode
			&& shortcuts.matches( "viewport.snap", event->key(), mods ) && model ) {
			showSnapMenu();
			return;
		}

		// select all (toggle) / deselect all (Blender A / Alt+A)
		if ( shortcuts.matches( "viewport.select.all", event->key(), mods ) && !freeCamera && model ) {
			selectAll( 0 );
			return;
		}
		if ( shortcuts.matches( "viewport.select.none", event->key(), mods ) && !freeCamera && model ) {
			selectAll( 2 );
			return;
		}

		int m = 0;
		if ( shortcuts.matches( "viewport.transform.move", event->key(), mods ) )
			m = 1;
		else if ( shortcuts.matches( "viewport.transform.rotate", event->key(), mods ) )
			m = 2;
		else if ( shortcuts.matches( "viewport.transform.scale", event->key(), mods ) )
			m = 3;

		if ( m && !riggingWeightPaintMode && !vertexPaintMode && !segmentPaintMode ) {
			// with picked elements, G/R/S transforms them; otherwise the node
			if ( editMode && !pickedElems.isEmpty() && gizmoBeginElement( m ) )
				return;
			if ( gizmoBegin( m ) )
				return;
		}

		// DELETE, THE TWO BLENDER KEYS:
		// X asks — the verts/edges/faces menu in edit mode, the confirmation in object mode — and Delete does
		// the obvious thing straight away.
		const bool delAsking = shortcuts.matches( "viewport.delete", event->key(), mods );
		const bool delNow = shortcuts.matches( "viewport.delete_now", event->key(), mods );
		if ( ( delAsking || delNow )
			&& !riggingWeightPaintMode && !vertexPaintMode && !segmentPaintMode ) {
			if ( editMode && !pickedElems.isEmpty() ) {
				if ( delAsking )
					showDeleteMenu();
				else
					deleteGeometry( pickMode == 3 ? 2 : ( pickMode == 2 ? 1 : 0 ) );
				return;
			}
			if ( !editMode && !objSelection.isEmpty() ) {
				deleteSelectedObjects( delAsking );
				return;
			}
		}

		// element pick modes (Blender: 1/2/3); Shift extends the enabled set,
		// so it is stripped before matching the binding
		const Qt::KeyboardModifiers pmMods = mods & ~Qt::ShiftModifier;
		int pm = 0;
		if ( shortcuts.matches( "viewport.pick_vertex", event->key(), pmMods ) )
			pm = 1;	// vertex bit
		else if ( shortcuts.matches( "viewport.pick_edge", event->key(), pmMods ) )
			pm = 2;	// edge bit
		else if ( shortcuts.matches( "viewport.pick_face", event->key(), pmMods ) )
			pm = 4;	// face bit
		if ( pm && editMode ) {
			if ( riggingWeightPaintMode )
				setRiggingWeightPaintBrushEnabled( false );
			if ( vertexPaintMode )
				setVertexPaintBrushEnabled( false );
			if ( segmentPaintMode )
				setSegmentPaintBrushEnabled( false );
			// Shift extends the enabled modes (multi-mode), plain sets a single one
			if ( event->modifiers() & Qt::ShiftModifier )
				setPickMode( pickMode ^ pm );
			else
				setPickMode( pm );
			emit gizmoStatus( tr( "Edit Mode - select  (click = pick, Ctrl+click = add, Shift+click = path select, G/R/S move, X delete, Shift+S snap)" ) );
			return;
		}
		if ( shortcuts.matches( "viewport.snap_cursor_median", event->key(), mods ) ) {
			cursorPos = pickedElems.isEmpty() ? Vector3() : pickedMedian();
			update();
			return;
		}
		if ( shortcuts.matches( "viewport.knife", event->key(), mods ) && editMode ) {
			beginKnife();
			return;
		}
		if ( shortcuts.matches( "viewport.repeat_last", event->key(), mods ) ) {
			repeatLastOperator();
			return;
		}
		if ( shortcuts.matches( "viewport.panel_to_cursor", event->key(), mods ) ) {
			emit redoPanelToCursor();
			return;
		}
		if ( shortcuts.matches( "viewport.select.checker", event->key(), mods ) && editMode ) {
			checkerDeselect();
			return;
		}
		// proportional editing: O toggles, Shift+O cycles the falloff curve
		// (works in edit mode for vertices and pose mode for bones)
		if ( shortcuts.matches( "viewport.proportional_falloff", event->key(), mods )
			 && ( editMode || poseMode ) ) {
			static const char * fn[8] = { "Smooth", "Sphere", "Root", "Inverse Square",
				"Sharp", "Linear", "Constant", "Random" };
			proportionalFalloff = ( proportionalFalloff + 1 ) % 8;
			emit gizmoStatus( tr( "Proportional falloff: %1" ).arg( QLatin1String( fn[proportionalFalloff] ) ) );
			return;
		}
		if ( shortcuts.matches( "viewport.proportional", event->key(), mods )
			 && ( editMode || poseMode ) ) {
			setProportionalEdit( !proportionalEdit );
			return;
		}
		if ( shortcuts.matches( "viewport.split", event->key(), mods ) && editMode ) {
			splitSelection();
			return;
		}
		if ( shortcuts.matches( "viewport.rip", event->key(), mods ) && editMode ) {
			ripSelection();
			return;
		}
		if ( shortcuts.matches( "viewport.bevel", event->key(), mods ) && editMode ) {
			bevelSelection();
			return;
		}
		// Normals. Inside is tested FIRST: its sequence is Outside's plus Shift,
		// and matches() on the Outside binding would otherwise swallow both.
		if ( shortcuts.matches( "viewport.normals_recalc_inside", event->key(), mods ) && editMode ) {
			recalcNormalsSelection( true );
			return;
		}
		if ( shortcuts.matches( "viewport.normals_recalc_outside", event->key(), mods ) && editMode ) {
			recalcNormalsSelection( false );
			return;
		}
		if ( shortcuts.matches( "viewport.normals_menu", event->key(), mods ) && editMode ) {
			showNormalsMenu();
			return;
		}
		if ( shortcuts.matches( "viewport.select.circle", event->key(), mods ) ) {
			beginCircleSelect();	// cursor placement moved to plain RMB (Blender)
			update();
			return;
		}
		// grow / shrink the selection (Blender Select More/Less); the keyboard
		// produces either Plus or Equal for the same physical key
		const int mlKey = ( event->key() == Qt::Key_Plus ) ? Qt::Key_Equal : event->key();
		if ( shortcuts.matches( "viewport.select.more", mlKey, mods ) ) {
			selectMoreLess( true );
			return;
		}
		if ( shortcuts.matches( "viewport.select.less", mlKey, mods ) ) {
			selectMoreLess( false );
			return;
		}
		if ( event->key() == Qt::Key_Escape && !pickedElems.isEmpty() ) {
			pickedElems.clear();
			update();
			return;
		}
	}

	// circle select arms in object mode too (edit mode handles it above)
	if ( shortcuts.matches( "viewport.select.circle", event->key(), mods ) && !editMode && model ) {
		beginCircleSelect();
		return;
	}

	// frame the current selection (Blender Numpad-.)
	if ( shortcuts.matches( "viewport.frame_selection", event->key(), mods ) && model ) {
		frameSelected();
		return;
	}

	// Blender-like free camera toggle (only reached when entering; the lockout
	// block above handles exiting). Frontal light is now Ctrl+Shift+F.
	if ( shortcuts.matches( "viewport.free_camera", event->key(), mods ) ) {
		setFreeCamera( true );
		return;
	}

	int	k = convertKeyCode( event->key(), event->modifiers() );
	if ( k >= 0 ) {
		kbdState = kbdState | ( 1ULL << k );
		if ( k != Key_Shift )
			return;
	} else {
		switch ( event->key() ) {
		case Qt::Key_Escape:
			doCompile = 1;

			if ( view == ViewWalk )
				doCenter = true;

			update();
			break;
		case Qt::Key_F:
		case Qt::Key_L:
		case Qt::Key_T:
			if ( event->modifiers() & Qt::ShiftModifier ) {
				if ( event->key() == Qt::Key_F ) {
					if ( !frontalLight ) {
						frontalLight = true;
						emit frontalLightChanged( true );
						update();
					}
				} else {
					float	d = ( event->key() == Qt::Key_T ? 0.0f : 90.0f );
					declination = d;
					planarAngle = d;
					if ( frontalLight ) {
						frontalLight = false;
						emit frontalLightChanged( false );
					}
					update();
				}
				return;
			}
			break;
		default:
			break;
		}
	}
	event->ignore();
}

void GLView::keyReleaseEvent( QKeyEvent * event )
{
	// key alone: a release can arrive after the modifier was already let go
	int	k = convertKeyCode( event->key(), event->modifiers(), true );
	if ( k >= 0 ) {
		kbdState = kbdState & ~( 1ULL << k );
		if ( k != Key_Shift )
			return;
	}
	event->ignore();
}

void GLView::mouseDoubleClickEvent( QMouseEvent * )
{
	/*
	doCompile = 1;
	if ( ! aViewWalk->isChecked() )
	doCenter = true;
	update();
	*/
}

void GLView::wwResetPathTrace()
{
	wwPtResetGen++;
	update();
}

namespace {
class WwSplitPillOverlay final : public QWidget
{
public:
	QString text;
	bool dragging = false;
	explicit WwSplitPillOverlay( QWidget * owner )
		: QWidget( owner, Qt::Tool | Qt::FramelessWindowHint )
	{
		setAttribute( Qt::WA_TranslucentBackground, true );
		setAttribute( Qt::WA_NoSystemBackground, true );
		setAttribute( Qt::WA_TransparentForMouseEvents, true );
		setAttribute( Qt::WA_ShowWithoutActivating, true );
		setAutoFillBackground( false );
	}
protected:
	void paintEvent( QPaintEvent * ) override
	{
		QPainter p( this );
		p.setRenderHint( QPainter::Antialiasing, true );
		const QRectF r = QRectF( rect() ).adjusted( 0.5, 0.5, -0.5, -0.5 );
		p.setBrush( QColor( 32, 34, 38, 230 ) );
		p.setPen( QPen( dragging ? QColor( 77, 140, 255, 255 ) : QColor( 99, 105, 118, 235 ), 1.0 ) );
		p.drawRoundedRect( r, 6.0, 6.0 );
		QFont pf = font();
		pf.setPointSizeF( 8.5 );
		pf.setBold( true );
		p.setFont( pf );
		p.setPen( QColor( 235, 238, 244 ) );
		p.drawText( r, Qt::AlignCenter, text );
	}
};

void wwUpdateSplitPill( GLView * v, bool show, qreal splitX, qreal mouseY, bool dragging )
{
	if ( !v ) return;
	auto * pill = static_cast<WwSplitPillOverlay *>( qobject_cast<QWidget *>( v->property( "wwSplitPillWidget" ).value<QObject *>() ) );
	if ( !show || !v->isVisible() ) {
		if ( pill && pill->isVisible() )
			pill->hide();
		return;
	}
	if ( !pill ) {
		pill = new WwSplitPillOverlay( QApplication::activeWindow() );
		v->setProperty( "wwSplitPillWidget", QVariant::fromValue<QObject *>( pill ) );
	}
	static const char * const kFlatNames[40] = {
		"Base Color / Diffuse", "Normal", "Roughness", "Metallic", "Ambient Occlusion",
		"Specular Weight", "Emissive", "Bent Normal", "Vertex Color", "Alpha", "Sky Visibility",
		"Specular Color", "Specular IOR / F0", "Diffuse Roughness", "Tangent Normal", "Height / Parallax",
		"Curvature", "Day/Night Emissive", "Tint Masks", "PBR Albedo Validator", "Vertex Alpha",
		"Wind Sway", "Leaf Flutter", "UVs / Texel Density", "Subsurface Weight", "Subsurface Color",
		"Coat Weight", "Coat Roughness", "Coat Color", "Fuzz Weight", "Fuzz Color",
		"Thin Film Weight", "Thin Film Thickness", "Transmission Weight", "Transmission Color",
		"Porosity", "Anisotropy", "Glints", "Solid", "Solid + Normals"
	};
	auto viewLabel = []( int id ) -> QString {
		if ( id == -1 ) return QStringLiteral( "Real-Time" );
		if ( id == -2 ) return QStringLiteral( "Path Traced" );
		return QLatin1StringView( kFlatNames[std::clamp( id, 0, 39 )] );
	};
	const int wwShadeMode = v->property( "wwShadingMode" ).isValid() ? v->property( "wwShadingMode" ).toInt() : 1;
	const int wwFlatCh = v->property( "wwFlatChannel" ).isValid() ? std::clamp( v->property( "wwFlatChannel" ).toInt(), 0, 39 ) : 0;
	const int viewA = v->property( "wwViewA" ).isValid() ? v->property( "wwViewA" ).toInt() : ( wwShadeMode == 0 ? wwFlatCh : ( wwShadeMode == 2 ? -2 : -1 ) );
	const int viewB = v->property( "wwViewB" ).isValid() ? v->property( "wwViewB" ).toInt() : wwFlatCh;
	pill->text = QStringLiteral( "%1  |  %2" ).arg( viewLabel( viewA ), viewLabel( viewB ) );
	pill->dragging = dragging;

	QFont pf = pill->font();
	pf.setPointSizeF( 8.5 );
	pf.setBold( true );
	const QFontMetricsF fm( pf );
	const int pw = int( std::ceil( fm.horizontalAdvance( pill->text ) + 18.0 ) );
	const int ph = 22;
	const int lx = int( std::lround( std::clamp( splitX - pw * 0.5, 6.0, std::max( 6.0, qreal( v->width() ) - pw - 6.0 ) ) ) );
	const qreal wantY = ( mouseY - ph - 12.0 >= 6.0 ) ? ( mouseY - ph - 12.0 ) : ( mouseY + 14.0 );
	const int ly = int( std::lround( std::clamp( wantY, 6.0, std::max( 6.0, qreal( v->height() ) - ph - 6.0 ) ) ) );
	const QPoint gpos = v->mapToGlobal( QPoint( lx, ly ) );
	pill->setGeometry( gpos.x(), gpos.y(), pw, ph );
	if ( !pill->isVisible() )
		pill->show();
	pill->raise();
	pill->update();
}
} // namespace

void GLView::mouseMoveEvent( QMouseEvent * event )
{
	if ( property( "wwSplitView" ).toBool() ) {
		const QPointF sp = getQMouseEventPosition( event );
		const double splitPx = double( wwSplitPos ) * double( std::max( width(), 1 ) );
		if ( wwSplitDragging ) {
			wwSplitPos = std::clamp( float( sp.x() / double( std::max( width(), 1 ) ) ), 0.02f, 0.98f );
			setCursor( Qt::SplitHCursor );
			wwUpdateSplitPill( this, true, double( wwSplitPos ) * double( std::max( width(), 1 ) ), sp.y(), true );
			update();
			event->accept();
			return;
		}
		if ( event->buttons() == Qt::NoButton ) {
			if ( std::abs( sp.x() - splitPx ) <= 8.0 )
				setCursor( Qt::SplitHCursor );
			else if ( cursor().shape() == Qt::SplitHCursor )
				unsetCursor();
		}
		wwUpdateSplitPill( this, false, 0.0, 0.0, false );
	} else {
		wwUpdateSplitPill( this, false, 0.0, 0.0, false );
	}
	{	// the place mode's hover (the camera keeps the move) and its yaw drag
		const QPointF cp = getQMouseEventPosition( event );
		if ( cellEditMouse( this, CellEditMouse::Move, cp.x(), cp.y(), ( event->buttons() & Qt::LeftButton ) != 0,
			int( event->modifiers() ) ) ) {
			event->accept();
			return;
		}
	}
	// a live grab takes the drag; without a grab the mode is transparent, so the
	// camera still orbits and the viewport behaves normally
	if ( physicsMouseMove( event ) ) {
		event->accept();
		return;
	}
	// Pose Mode hover highlight: light the bone under the cursor
	if ( poseMode && !gizmoMode ) {
		int h = poseBoneAt( getQMouseEventPosition( event ) );
		if ( h != poseHoverBone ) {
			poseHoverBone = h;
			update();
		}
	}
	// The Overlays armature lights the bone under the cursor too, and names it.
	if ( skeletonOverlay && !poseMode && !gizmoMode )
		setSkeletonOverlayHover( skeletonOverlayBoneAt( getQMouseEventPosition( event ) ) );

	// knife rubber band follows the cursor (also while MMB-orbiting)
	if ( knifeActive ) {
		knifeHoverValid = knifeProbe( getQMouseEventPosition( event ), knifeHoverPt );
		update();
	}

	// loop-cut ring preview follows the cursor (also while MMB-orbiting)
	if ( loopCutActive ) {
		loopCutProbe( getQMouseEventPosition( event ) );
		update();
	}

	if ( gizmoMode ) {
		// Blender: the drag is unbounded — the mouse is grabbed for the whole gesture, and at a screen edge
		// the cursor wraps to the opposite side.
		if ( QScreen * scr = screen() ) {
			QRect sg = scr->geometry();
			QPoint gl( int( event->globalPosition().x() ), int( event->globalPosition().y() ) );
			QPoint wrapped = gl;
			if ( gl.x() <= sg.left() )
				wrapped.setX( sg.right() - 1 );
			else if ( gl.x() >= sg.right() )
				wrapped.setX( sg.left() + 1 );
			if ( gl.y() <= sg.top() )
				wrapped.setY( sg.bottom() - 1 );
			else if ( gl.y() >= sg.bottom() )
				wrapped.setY( sg.top() + 1 );
			if ( wrapped != gl ) {
				gizmoWrapOffset += gl - wrapped;
				QCursor::setPos( scr, wrapped );
			}
		}
		auto gp = getQMouseEventPosition( event );
		gizmoUpdate( QPoint( (int)gp.x(), (int)gp.y() ) + gizmoWrapOffset, event->modifiers() );
		return;
	}

	// Fly look has priority over every modal viewport tool. Weight Paint stays
	// active underneath and resumes when fly mode exits.
	if ( freeCamera ) {
		if ( flyRawInput && flyGrab )
			return;	// Win32 WM_INPUT drives zero-resistance raw look deltas (never fight with SetCursorPos)
		// Fallback (non-Win32 / RDP / synthetic flycheck): use exact integer center so odd width/height never
		// creates a -0.5 px warp-feedback pull loop, and filter synthetic SetCursorPos arrivals.
		const QPoint center( width() / 2, height() / 2 );
		const QPointF c( center );
		auto p = getQMouseEventPosition( event );
		// the first move after a refocus is where the cursor came back, not a look: re-centre only
		if ( wwFlyResyncOnly( flyResync ) ) {
			if ( flyGrab )
				QCursor::setPos( mapToGlobal( center ) );
			return;
		}
		if ( flyGrab && event->globalPosition().toPoint() == mapToGlobal( center ) )
			return;
		float ldx = float( p.x() - c.x() );
		float ldy = float( p.y() - c.y() );
		if ( ldx != 0.0f || ldy != 0.0f ) {
			freeCameraLook( ldy * 0.2f, ldx * 0.2f );
			if ( flyGrab )
				QCursor::setPos( mapToGlobal( center ) );
		}
		return;
	}

	// Rigging weight paint: one swept pass covers the full segment between mouse
	// events. This stays continuous without projecting every vertex once per
	// synthetic dab. MMB is allowed through to the shared orbit/pan path below.
	if ( riggingWeightPaintMode && riggingWeightPaintBrushEnabled ) {
		riggingWeightPaintPos = getQMouseEventPosition( event );
		if ( riggingWeightPaintStroke ) {
			auto now = std::chrono::steady_clock::now();
			if ( std::chrono::duration_cast<std::chrono::milliseconds>(
				now - riggingWeightPaintSampleTime ).count() < 8 ) {
				update();
				return;
			}
			applyRiggingWeightPaintBrush( riggingWeightPaintLastSample, riggingWeightPaintPos );
			riggingWeightPaintLastSample = riggingWeightPaintPos;
			riggingWeightPaintSampleTime = now;
			update();
			return;
		}
		update();
		if ( !( event->buttons() & Qt::MiddleButton ) )
			return;
	}

	if ( vertexPaintMode && vertexPaintBrushEnabled ) {
		vertexPaintPos = getQMouseEventPosition( event );
		if ( vertexPaintStroke ) {
			auto now = std::chrono::steady_clock::now();
			if ( std::chrono::duration_cast<std::chrono::milliseconds>(
				now - vertexPaintSampleTime ).count() < 8 ) {
				update();
				return;
			}
			applyVertexPaintBrush( vertexPaintLastSample, vertexPaintPos );
			vertexPaintLastSample = vertexPaintPos;
			vertexPaintSampleTime = now;
			update();
			return;
		}
		update();
		if ( !( event->buttons() & Qt::MiddleButton ) )
			return;
	}

	if ( segmentPaintMode && segmentPaintBrushEnabled ) {
		segmentPaintPos = getQMouseEventPosition( event );
		if ( segmentPaintStroke ) {
			auto now = std::chrono::steady_clock::now();
			if ( std::chrono::duration_cast<std::chrono::milliseconds>(
				now - segmentPaintSampleTime ).count() < 8 ) { update(); return; }
			applySegmentPaintBrush( segmentPaintLastSample, segmentPaintPos );
			segmentPaintLastSample = segmentPaintPos;
			segmentPaintSampleTime = now;
			update();
			return;
		}
		update();
		if ( !( event->buttons() & Qt::MiddleButton ) ) return;
	}

	// circle select: the brush follows the cursor and keeps painting while held
	if ( circleSelecting ) {
		circleSelectPos = getQMouseEventPosition( event );
		if ( circlePainting ) {
			lastCircleStroke.append( circleSelectPos );
			applyCircleSelect( circleSelectPos, false );
		} else if ( circleErasing ) {
			applyCircleSelect( circleSelectPos, true );
		}
		update();
		return;
	}

	// box select: grow the rubber-band rectangle
	if ( boxSelectDrag ) {
		boxSelectCur = getQMouseEventPosition( event ).toPoint();
		update();
		return;
	}

	// dragging the navigation gizmo ring orbits the view
	if ( navGizmoDrag ) {
		auto newPos = getQMouseEventPosition( event );
		mouseRot += Vector3( float( newPos.y() - lastPos.y() ) * 0.5f, 0.0f,
		                     float( newPos.x() - lastPos.x() ) * 0.5f );
		lastPos = newPos;
		view = ViewUser;
		return;
	}

	// hover highlighting of the navigation gizmo balls
	if ( !mouseButtonState && scene->hasOption( Scene::ShowAxes ) && !cleanView ) {
		int h = navGizmoHitTest( getQMouseEventPosition( event ) );
		int hoverBall = ( h >= 0 && h < 6 ) ? h : -1;
		if ( hoverBall != navGizmoHover ) {
			navGizmoHover = hoverBall;
			update();
		}
	}

	// hover highlighting of the gizmo handles
	if ( gizmoHandlesOn && !cleanView && !mouseButtonState && model ) {
		int h = gizmoHandleHitTest( getQMouseEventPosition( event ) );
		if ( h != gizmoHover ) {
			gizmoHover = h;
			update();
		}
	}

	auto	newPos = getQMouseEventPosition( event );
	float	dx = newPos.x() - lastPos.x();
	float	dy = newPos.y() - lastPos.y();
	Qt::MouseButtons	buttonMask = Qt::MouseButtons( mouseButtonState );

	if ( ( buttonMask | event->buttons() ) != buttonMask ) [[unlikely]] {
		// work around button events being lost after activating the context menu
		buttonMask = buttonMask | event->buttons();
		mouseButtonState = std::uint32_t( buttonMask );
		dx = 0.0f;
		dy = 0.0f;
	}

	// Blender-style viewport navigation: plain MMB orbits and Shift+MMB
	// pans. LMB is reserved for selection and tools; it never transforms the
	// camera. Explicit legacy item/light transforms keep their own LMB chords.
	if ( buttonMask & Qt::MiddleButton ) {
		if ( event->modifiers() & Qt::ShiftModifier ) {
			// Convert logical screen pixels to view-plane world units at the model's current camera depth.
			float hh = float( std::max( height(), 1 ) );
			float worldPerPixel;
			if ( perspectiveMode || view == ViewWalk ) {
				float depth = std::max( float( Dist * 2.0 ), 0.01f );
				if ( scene ) {
					float sceneDepth = -( viewTransform() * scene->bounds().center )[2];
					if ( sceneDepth > 0.01f )
						depth = sceneDepth;
				}
				float tanHalfFov = float( std::tan( ( cfg.fov / Zoom ) / 360.0 * M_PI ) );
				worldPerPixel = 2.0f * depth * tanHalfFov / hh;
			} else {
				worldPerPixel = 2.0f * float( Dist / Zoom ) / hh;
			}
			mouseMov += Vector3( dx * worldPerPixel, -dy * worldPerPixel, 0.0f );
		} else {
			mouseRot += Vector3( dy * 0.5f, 0.0f, dx * 0.5f );
		}
	} else if ( buttonMask & Qt::LeftButton ) {
		if ( kbd( Key_RotateXY ) || kbd( Key_RotateZ ) || kbd( Key_Scale ) || kbd( Key_TranslateXY ) )
			transformItem( dx, dy );
		else if ( !frontalLight && ( event->modifiers() & Qt::ShiftModifier ) )
			rotateLight( dy * 0.5f, dx * 0.5f );
	} else if ( buttonMask & Qt::RightButton ) {
		setDistance( Dist - (dx + dy) * (axis / (qMax( width(), height() ) + 1)) );
	}

	lastPos = newPos;
}

void GLView::mousePressEvent( QMouseEvent * event )
{
	if ( event->button() == Qt::LeftButton && property( "wwSplitView" ).toBool() ) {
		const QPointF sp = getQMouseEventPosition( event );
		const double splitPx = double( wwSplitPos ) * double( std::max( width(), 1 ) );
		if ( std::abs( sp.x() - splitPx ) <= 8.0 ) {
			wwSplitDragging = true;
			setCursor( Qt::SplitHCursor );
			wwUpdateSplitPill( this, true, splitPx, sp.y(), true );
			event->accept();
			return;
		}
	}
	{	// the place mode's drop
		const QPointF cp = getQMouseEventPosition( event );
		if ( cellEditMouse( this, CellEditMouse::Press, cp.x(), cp.y(), event->button() == Qt::LeftButton,
			int( event->modifiers() ) ) ) {
			event->accept();
			return;
		}
	}
	if ( physicsMousePress( event ) ) {
		event->accept();
		return;
	}
	if ( gizmoMode ) {
		// MMB during a modal transform: smart axis lock - constrain to the
		// axis whose screen direction best matches the drag so far (Blender)
		if ( event->button() == Qt::MiddleButton && !elemTransform ) {
			QPointF p = getQMouseEventPosition( event );
			QPointF d = p - QPointF( gizmoStartPos );
			QPointF sp;
			if ( std::hypot( d.x(), d.y() ) > 3.0 && worldToScreen( gizmoPivotWorld, sp ) ) {
				int best = 0;
				float bestDot = -1.0f;
				for ( int i = 0; i < 3; i++ ) {
					Vector3 u;
					u[i] = 1.0f;
					QPointF ap;
					if ( !worldToScreen( gizmoPivotWorld + ( gizmoBasisM * u ) * float( Dist * 0.25 ), ap ) )
						continue;
					QPointF av = ap - sp;
					float al = float( std::hypot( av.x(), av.y() ) );
					float dl = float( std::hypot( d.x(), d.y() ) );
					if ( al < 1.0e-3f || dl < 1.0e-3f )
						continue;
					float dot = std::fabs( float( av.x() * d.x() + av.y() * d.y() ) ) / ( al * dl );
					if ( dot > bestDot ) {
						bestDot = dot;
						best = i + 1;
					}
				}
				if ( best ) {
					gizmoAxis = best;
					gizmoPlane = 0;
					gizmoAxisLocal = false;
					gizmoBasisM = gizmoBasisOrig;
					gizmoUpdate( QPoint( int( p.x() ), int( p.y() ) ), event->modifiers() );
				}
			}
			gizmoSwallowClick = true;
			return;
		}
		gizmoEnd( event->button() == Qt::LeftButton );
		gizmoSwallowClick = true;
		return;
	}

	// Fly mode owns the mouse even when Weight Paint or a selection gadget is
	// active underneath. A click confirms/exits fly mode, matching Blender.
	if ( freeCamera ) {
		setFreeCamera( false );
		lastPos = getQMouseEventPosition( event );
		return;
	}

	if ( riggingWeightPaintMode && riggingWeightPaintBrushEnabled ) {
		riggingWeightPaintPos = getQMouseEventPosition( event );
		if ( event->button() == Qt::LeftButton ) {
			riggingWeightPaintStroke = true;
			riggingWeightPaintLastSample = riggingWeightPaintPos;
			riggingWeightPaintProjectionValid = false;
			riggingWeightPaintSampleTime = std::chrono::steady_clock::now();
			emit riggingWeightStrokeBegan();
			applyRiggingWeightPaintBrush( riggingWeightPaintPos, riggingWeightPaintPos );
			mouseButtonState |= std::uint32_t( event->button() );
			update();
			return;
		}
		// MMB and Shift+MMB continue into the normal orbit/pan handler. RMB
		// likewise continues to the normal click path so release drops the
		// gizmo / 3D cursor without tearing down the mode.
	}

	if ( vertexPaintMode && vertexPaintBrushEnabled ) {
		vertexPaintPos = getQMouseEventPosition( event );
		if ( event->button() == Qt::LeftButton ) {
			vertexPaintStroke = true;
			vertexPaintLastSample = vertexPaintPos;
			vertexPaintProjectionValid = false;
			vertexPaintSampleTime = std::chrono::steady_clock::now();
			emit vertexPaintStrokeBegan();
			applyVertexPaintBrush( vertexPaintPos, vertexPaintPos );
			mouseButtonState |= std::uint32_t( event->button() );
			update();
			return;
		}
	}

	if ( segmentPaintMode && segmentPaintBrushEnabled ) {
		segmentPaintPos = getQMouseEventPosition( event );
		if ( event->button() == Qt::LeftButton ) {
			segmentPaintStroke = true;
			segmentPaintLastSample = segmentPaintPos;
			segmentPaintProjectionValid = false;
			segmentPaintSampleTime = std::chrono::steady_clock::now();
			emit segmentPaintStrokeBegan();
			applySegmentPaintBrush( segmentPaintPos, segmentPaintPos );
			mouseButtonState |= std::uint32_t( event->button() );
			update();
			return;
		}
	}

	// loop cut armed (Ctrl+R): LMB confirms the centered cut, RMB cancels,
	// MMB orbits
	if ( loopCutActive ) {
		if ( event->button() == Qt::LeftButton ) {
			loopCutConfirmRing();
			gizmoSwallowClick = true;
			return;
		}
		if ( event->button() == Qt::RightButton ) {
			cancelLoopCut();
			// keep this click from dropping the gizmo on release
			pressPos = QPointF( -10000.0, -10000.0 );
			return;
		}
		// MMB continues into the normal orbit handler
	}

	// knife armed (K): LMB places cut points, RMB cancels, MMB orbits
	if ( knifeActive ) {
		if ( event->button() == Qt::LeftButton ) {
			knifeAddPoint( getQMouseEventPosition( event ) );
			gizmoSwallowClick = true;
			return;
		}
		if ( event->button() == Qt::RightButton ) {
			cancelKnife();
			// keep this click from dropping the gizmo on release
			pressPos = QPointF( -10000.0, -10000.0 );
			return;
		}
		// MMB continues into the normal orbit handler
	}

	// circle select armed (C): LMB paints select, MMB paints deselect,
	// RMB / Esc exits the gadget
	if ( circleSelecting ) {
		auto cp = getQMouseEventPosition( event );
		circleSelectPos = cp;
		if ( event->button() == Qt::LeftButton ) {
			recordSelection();	// one undo step per paint stroke
			circlePainting = true;
			lastCircleStroke.clear();	// record the stroke for the redo panel
			lastCircleStroke.append( cp );
			lastCircleStrokeRad = circleSelectRadius;
			applyCircleSelect( cp, false );
		} else if ( event->button() == Qt::MiddleButton ) {
			recordSelection();
			circleErasing = true;
			applyCircleSelect( cp, true );
		} else if ( event->button() == Qt::RightButton ) {
			circleSelecting = false;
			circlePainting = circleErasing = false;
			unsetCursor();
			emit gizmoStatus( QString() );
			// keep this click from dropping the gizmo on release
			lastPos = cp;
			pressPos = QPointF( -10000.0, -10000.0 );
			update();
			return;
		}
		mouseButtonState |= std::uint32_t( event->button() );
		update();
		return;
	}

	// box select armed (B): left-drag rubber-bands a rectangle, right-click cancels
	if ( boxSelecting ) {
		if ( event->button() == Qt::LeftButton ) {
			boxSelectDrag = true;
			boxSelectStart = boxSelectCur = getQMouseEventPosition( event ).toPoint();
			mouseButtonState |= std::uint32_t( event->button() );
		} else if ( event->button() == Qt::RightButton ) {
			boxSelecting = false;
			unsetCursor();
			emit gizmoStatus( tr( "Box select cancelled" ) );
			// keep this click from dropping the gizmo on release
			pressPos = QPointF( -10000.0, -10000.0 );
		}
		update();
		return;
	}

	// Blender-style navigation gizmo: click an axis ball to snap the view,
	// or click/drag the surrounding ring to orbit. Only plain left-clicks are
	// intercepted so Shift/Ctrl multi-select clicks always reach the viewport.
	if ( event->button() == Qt::LeftButton && scene->hasOption( Scene::ShowAxes ) && !cleanView
		&& !( event->modifiers() & ( Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier ) ) ) {
		int h = navGizmoHitTest( getQMouseEventPosition( event ) );
		if ( h >= 0 && h < 6 ) {
			snapToAxis( h );
			gizmoSwallowClick = true;
			mouseButtonState |= std::uint32_t( event->button() );
			return;
		} else if ( h == 6 ) {
			navGizmoDrag = true;
			mouseButtonState |= std::uint32_t( event->button() );
			lastPos = getQMouseEventPosition( event );
			pressPos = lastPos;
			return;
		}
	}

	// grabbing a gizmo handle starts a constrained drag; releasing commits. checked before element picking so
	// the handles stay usable in edit mode.
	if ( gizmoHandlesOn && !cleanView && event->button() == Qt::LeftButton && view != ViewWalk
		&& !kbdState && !( event->modifiers() & ( Qt::AltModifier | Qt::ShiftModifier ) ) ) {
		auto p = getQMouseEventPosition( event );
		int h = gizmoHandleHitTest( p );
		if ( h ) {
			// 1-3 arrows, 4 center, 5-7 rings, 8-10 boxes, 11 view ring, 12-14 planes
			int mode = ( h == 11 ) ? 2 : ( h >= 12 ? 1 : ( h >= 8 ? 3 : ( h >= 5 ? 2 : 1 ) ) );
			bool started = ( editMode && !pickedElems.isEmpty() ) ? gizmoBeginElement( mode ) : gizmoBegin( mode );
			if ( started ) {
				gizmoAxis = ( h == 4 || h == 11 || h >= 12 ) ? 0 : ( h >= 8 ? h - 7 : ( h >= 5 ? h - 4 : h ) );
				if ( h >= 12 )
					gizmoPlane = h - 11;
				gizmoStartPos = QPoint( int( p.x() ), int( p.y() ) );
				gizmoHandleDrag = true;
				mouseButtonState |= std::uint32_t( event->button() );
				gizmoUpdate( gizmoStartPos, event->modifiers() );
				return;
			}
		}
	}

	// NOTE: edit-mode element picking is deferred to mouseReleaseEvent and only
	// runs when the click barely moved, so orbiting the camera with LMB (incl.
	// Ctrl/Shift held) no longer selects or deselects geometry.

	mouseButtonState |= std::uint32_t( event->button() );
	if ( event->button() == Qt::ForwardButton || event->button() == Qt::BackButton ) {
		event->ignore();
		return;
	}

	lastPos = getQMouseEventPosition( event );

	pressPos = lastPos;
}

void GLView::mouseReleaseEvent( QMouseEvent * event )
{
	if ( wwSplitDragging && event->button() == Qt::LeftButton ) {
		wwSplitDragging = false;
		wwUpdateSplitPill( this, false, 0.0, 0.0, false );
		update();
		event->accept();
		return;
	}
	{	// the place mode's commit
		const QPointF cp = getQMouseEventPosition( event );
		if ( cellEditMouse( this, CellEditMouse::Release, cp.x(), cp.y(), event->button() == Qt::LeftButton,
			int( event->modifiers() ) ) ) {
			event->accept();
			return;
		}
	}
	if ( physicsMouseRelease( event ) ) {
		event->accept();
		return;
	}
	if ( riggingWeightPaintMode && riggingWeightPaintBrushEnabled
		&& riggingWeightPaintStroke && event->button() == Qt::LeftButton ) {
		QPointF releasePos = getQMouseEventPosition( event );
		// Most releases arrive at the same position as the last move event. Avoid
		// projecting/sampling the full brush a second time there; it was pure work
		// in normal mode and an unintended extra dab with Accumulate enabled.
		QPointF releaseDelta = releasePos - riggingWeightPaintLastSample;
		if ( std::hypot( releaseDelta.x(), releaseDelta.y() ) >= 0.5 )
			applyRiggingWeightPaintBrush( riggingWeightPaintLastSample, releasePos );
		riggingWeightPaintLastSample = releasePos;
		riggingWeightPaintStroke = false;
		riggingWeightPaintProjectionValid = false;
		riggingWeightPaintScreen.clear();
		riggingWeightPaintCandidates.clear();
		mouseButtonState &= ~( std::uint32_t( event->button() ) );
		emit riggingWeightStrokeEnded( true );
		update();
		return;
	}
	if ( vertexPaintMode && vertexPaintBrushEnabled
		&& vertexPaintStroke && event->button() == Qt::LeftButton ) {
		QPointF releasePos = getQMouseEventPosition( event );
		QPointF releaseDelta = releasePos - vertexPaintLastSample;
		if ( std::hypot( releaseDelta.x(), releaseDelta.y() ) >= 0.5 )
			applyVertexPaintBrush( vertexPaintLastSample, releasePos );
		vertexPaintLastSample = releasePos;
		vertexPaintStroke = false;
		vertexPaintProjectionValid = false;
		vertexPaintScreen.clear();
		vertexPaintCandidates.clear();
		mouseButtonState &= ~( std::uint32_t( event->button() ) );
		emit vertexPaintStrokeEnded( true );
		update();
		return;
	}
	if ( segmentPaintMode && segmentPaintBrushEnabled
		&& segmentPaintStroke && event->button() == Qt::LeftButton ) {
		QPointF releasePos = getQMouseEventPosition( event );
		QPointF delta = releasePos - segmentPaintLastSample;
		if ( std::hypot( delta.x(), delta.y() ) >= 0.5 )
			applySegmentPaintBrush( segmentPaintLastSample, releasePos );
		segmentPaintLastSample = releasePos;
		segmentPaintStroke = false;
		segmentPaintProjectionValid = false;
		segmentPaintScreen.clear();
		segmentPaintCandidates.clear();
		mouseButtonState &= ~( std::uint32_t( event->button() ) );
		emit segmentPaintStrokeEnded( true );
		update();
		return;
	}
	// circle select: end the paint stroke but stay armed
	if ( circleSelecting && ( circlePainting || circleErasing ) ) {
		bool wasSelect = circlePainting;
		circlePainting = false;
		circleErasing = false;
		mouseButtonState &= ~( std::uint32_t( event->button() ) );
		if ( wasSelect && !lastCircleStroke.isEmpty() ) {
			lastGestureKind = 2;	// arm the gesture redo panel's Deselect
			emit circleSelectApplied();
		}
		update();
		return;
	}

	// finish a box select: apply the rectangle, then disarm
	if ( boxSelectDrag ) {
		boxSelectDrag = false;
		boxSelecting = false;
		mouseButtonState &= ~( std::uint32_t( event->button() ) );
		unsetCursor();
		QRect r = QRect( boxSelectStart, getQMouseEventPosition( event ).toPoint() ).normalized();
		if ( r.width() >= 2 && r.height() >= 2 )
			applyBoxSelect( r, event->modifiers() );
		else
			emit gizmoStatus( tr( "Box select cancelled" ) );
		update();
		return;
	}

	if ( navGizmoDrag ) {
		navGizmoDrag = false;
		mouseButtonState &= ~( std::uint32_t( event->button() ) );
		return;
	}

	if ( gizmoHandleDrag ) {
		gizmoHandleDrag = false;
		mouseButtonState &= ~( std::uint32_t( event->button() ) );
		gizmoEnd( true );
		return;
	}

	if ( gizmoSwallowClick ) {
		gizmoSwallowClick = false;
		mouseButtonState &= ~( std::uint32_t( event->button() ) );
		return;
	}

	mouseButtonState &= ~( std::uint32_t( event->button() ) );

	auto	evtPos = getQMouseEventPosition( event );
#ifdef Q_OS_LINUX
	bool	isColorPicker = bool( event->modifiers() & ( Qt::AltModifier | Qt::ControlModifier ) );
#else
	bool	isColorPicker = bool( event->modifiers() & Qt::AltModifier );
#endif
	// in edit mode Alt+click / Ctrl+click on the select button are selection
	// clicks (edge loop / extend, Blender), never the background color picker
	if ( editMode && pickMode && event->button() == selectMouseButton() )
		isColorPicker = false;
	if ( model && ( pressPos - evtPos ).manhattanLength() <= 3 ) {
		if ( event->button() == Qt::ForwardButton || event->button() == Qt::BackButton
			|| event->button() == Qt::MiddleButton ) {
			event->ignore();
			return;
		}

		// Pose Mode: a click picks the nearest bone (not the mesh under it) and selects that bone node, so the
		// existing G/R/S transform poses it.
		if ( poseMode && event->button() == selectMouseButton() && !isColorPicker ) {
			int bone = poseBoneAt( evtPos );
			if ( bone >= 0 ) {
				const bool extend = event->modifiers() & ( Qt::ShiftModifier | Qt::ControlModifier );
				objectSelectClick( bone, extend );
				scene->currentBlock = model->getBlockIndex( bone );
				scene->currentIndex = scene->currentBlock;
				emit poseBonePicked( bone );
				emit clicked( model->getBlockIndex( bone ) );
			} else if ( !( event->modifiers() & ( Qt::ShiftModifier | Qt::ControlModifier ) ) ) {
				objectSelectClick( -1, false );   // click empty = clear selection
			}
			update();
			return;
		}

		// THE OVERLAYS ARMATURE IS CLICKABLE:
		// bungo, 2026-09-11: the bone view is to mirror the Skeleton Manager, and "click a bone in the
		// viewport -> its row is current and visible in the manager" is half of what mirroring means.
		if ( skeletonOverlay && !poseMode && !editMode && !riggingWeightPaintMode
			 && !vertexPaintMode && !segmentPaintMode
			 && event->button() == selectMouseButton() && !isColorPicker ) {
			const int bone = skeletonOverlayBoneAt( evtPos );
			if ( bone >= 0 ) {
				const bool extend = event->modifiers() & ( Qt::ShiftModifier | Qt::ControlModifier );
				objectSelectClick( bone, extend );
				scene->currentBlock = model->getBlockIndex( bone );
				scene->currentIndex = scene->currentBlock;
				emit poseBonePicked( bone );
				emit clicked( model->getBlockIndex( bone ) );
				update();
				return;
			}
		}

		// edit-mode element picking happens here (on a click, not a drag) so
		// camera orbiting never changes the selection: click = pick,
		// Ctrl+click = extend/toggle, Shift+click = shortest-path,
		// Alt+click = edge loop (Shift+Alt extends it) - all Blender
		if ( editMode && pickMode && event->button() == selectMouseButton() && !isColorPicker ) {
			auto p = evtPos;
			if ( event->modifiers() & Qt::AltModifier ) {
				if ( !selectEdgeLoop( p, bool( event->modifiers() & Qt::ShiftModifier ) ) )
					emit gizmoStatus( tr( "Edge loop: no edge under the cursor" ) );
			} else if ( event->modifiers() & Qt::ShiftModifier ) {
				pickPathSelect( p );
			} else {
				pickElementAt( p, bool( event->modifiers() & Qt::ControlModifier ) );
			}
			update();
			return;
		}

		// THE CELL VIEW'S PICK.
		if ( !isColorPicker && event->button() == selectMouseButton() ) {
			Vector3 cellRayO, cellRayD;
			mouseRayWorld( QPointF( evtPos ), cellRayO, cellRayD );
			const float cellO[3] = { cellRayO[0], cellRayO[1], cellRayO[2] };
			const float cellD[3] = { cellRayD[0], cellRayD[1], cellRayD[2] };
			if ( wwCellProbeViewPick( scene, cellO, cellD ) ) {	// a probe, in a Pass
				update();
				return;
			}
			if ( cellPickClick( model, cellO, cellD ) ) {
				update();
				return;
			}
		}

		if ( !isColorPicker && event->button() == selectMouseButton() ) {
			bool shift = bool( event->modifiers() & Qt::ShiftModifier );
			// in object mode Shift OR Ctrl extends the multi-selection (Blender
			// accepts both); Shift alone also drives indexAt()'s vertex cycling
			bool extend = shift || bool( event->modifiers() & Qt::ControlModifier );
			QModelIndex idx = indexAt( evtPos, editMode ? shift : false );
			scene->currentBlock = model->getBlockIndex( idx );
			scene->currentIndex = idx.sibling( idx.row(), 0 );

			if ( !editMode ) {
				// resolve the nearest NiAVObject and update the object selection
				int av = idx.isValid() ? model->getBlockNumber( scene->currentBlock ) : -1;
				while ( av >= 0 && !model->blockInherits( model->getBlockIndex( av ), "NiAVObject" ) )
					av = model->getParent( av );
				objectSelectClick( av, extend );
			}

			if ( idx.isValid() ) {
#if 0
				// this makes vertex selection slow, and may no longer be needed with newer Qt versions
				emit clicked( QModelIndex() ); // HACK: To get Block Details to update
#endif
				emit clicked( idx );
			}

		} else if ( isColorPicker ) {
			// Color Picker / Eyedrop tool
			if ( vkPureMode ) {
				QImage img = grabFramebuffer();
				const QPoint pt = ( evtPos * devicePixelRatioF() ).toPoint();
				if ( !img.isNull() && img.rect().contains( pt ) ) {
					QColor what = QColor( img.pixel( pt ) );
					setBackground( Color4( what.redF(), what.greenF(), what.blueF(), what.alphaF() ) );
				}
			} else {
			auto	prvContext = pushGLContext();
			{
				QOpenGLFramebufferObjectFormat fboFmt;
				fboFmt.setTextureTarget( GL_TEXTURE_2D );
				fboFmt.setInternalTextureFormat( GL_SRGB8 );
				fboFmt.setMipmap( false );
				fboFmt.setAttachment( QOpenGLFramebufferObject::Attachment::Depth );

				QOpenGLFramebufferObject fbo( pixelWidth, pixelHeight, fboFmt );
				fbo.bind();

				paintGL();

				fbo.release();

				QImage img( fbo.toImage() );

				QColor what = QColor( img.pixel( ( evtPos * devicePixelRatioF() ).toPoint() ) );

				glClearColor( what.redF(), what.greenF(), what.blueF(), what.alphaF() );
				// qDebug() << what;
			}
			popGLContext( prvContext );
			}
		}

		update();
	}

	// a plain click (not a drag) on the cursor-place button drops the gizmo /
	// 3D cursor on the surface under the mouse (select/place buttons swappable)
	if ( event->button() == cursorPlaceButton() && !isColorPicker && model
		&& ( pressPos - evtPos ).manhattanLength() <= 10 ) {
		placeCursor( evtPos );
		update();
	}
}

void GLView::wheelEvent( QWheelEvent * event )
{
	if ( cellEditMouse( this, CellEditMouse::Wheel, event->position().x(), event->position().y(), false,
		int( event->modifiers() ), event->angleDelta().y() ) ) {	// R + wheel turns the ghost
		event->accept();
		return;
	}
	// Fly mode owns the wheel even if a paint/selection tool remains active.
	if ( freeCamera ) {
		freeCamSpeed *= ( event->angleDelta().y() > 0 ) ? 1.25f : 0.8f;
		freeCamSpeed = std::min( std::max( freeCamSpeed, 0.05f ), 50.0f );
		emit gizmoStatus( tr( "Fly speed: %1x (scroll to adjust)" ).arg( double( freeCamSpeed ), 0, 'f', 2 ) );
		return;
	}

	// while the physics hand has hold of something the wheel belongs to it: push
	// and pull along the beam, or roll with Ctrl. It declines when nothing is
	// held, so the wheel still zooms the rest of the time.
	if ( physicsWheel( event ) ) {
		update();
		return;
	}

	// loop cut: the wheel sets the number of cuts (Blender)
	if ( loopCutActive ) {
		loopCutTyped = -1;
		loopCutCuts = std::clamp(
			loopCutCuts + ( event->angleDelta().y() > 0 ? 1 : -1 ), 1, 64 );
		emit gizmoStatus( tr( "Loop Cut: %1 cut(s) — LMB confirms" ).arg( loopCutCuts ) );
		update();
		return;		// no zoom mid-gesture
	}

	// circle select: the scroll wheel resizes the brush (Blender)
	if ( circleSelecting ) {
		float d = ( event->angleDelta().y() > 0 ) ? 1.15f : ( 1.0f / 1.15f );
		circleSelectRadius = std::min( std::max( circleSelectRadius * d, 4.0f ), 400.0f );
		update();
		return;
	}

	if ( view == ViewWalk ) {
		mouseMov += Vector3( 0, 0, double( event->angleDelta().y() ) / 4.0 ) * scale();
	} else {
		if (event->angleDelta().y() < 0)
			setDistance( Dist * Settings::zoomOutScale );
		else
			setDistance( Dist * Settings::zoomInScale );
	}
}

void GLView::transformItem( float dx, float dy )
{
	if ( !( std::max( std::fabs( dx ), std::fabs( dy ) ) > 0.01f ) )
		return;
	if ( !( scene->nifModel && scene->renderer && scene->currentBlock.isValid() ) )
		return;
	NifModel *	nif = const_cast< NifModel * >( scene->nifModel );
	QModelIndex	iBlock = scene->currentBlock;
	if ( !nif->blockInherits( iBlock, { "BSGeometry", "BSTriShape", "NiNode", "NiTriBasedGeom" } ) )
		return;
	Node *	node = scene->getNode( nif, iBlock );
	if ( !node )
		return;
	Shape *	shape = dynamic_cast< Shape * >( node );
	if ( shape && shape->iSkin.isValid() )
		return;
	dx = dx * 2.0f / float( width() );
	dy = dy * -2.0f / float( height() );
	if ( kbd( Key_TranslateXY ) ) {
		if ( !scene->renderer || !scene->renderer->globalUniforms )
			return;
		glProjection( 0, 0 );
		Matrix4	m( &( scene->renderer->globalUniforms->projectionMatrix[0][0] ) );
		m = m * scene->view;
		if ( auto p = node->parentNode(); p )
			m = m * p->worldTrans();
		FloatVector4	v0( 0.0f );
		if ( shape && !shape->verts.isEmpty() ) {
			const Vector3 *	vp = shape->verts.constData();
			int	n = int( shape->verts.size() );
			for ( int i = 0; i < n; i++, vp++ )
				v0 += FloatVector4::convertVector3( vp->data() );
			v0 = v0 / float( n );
		}
		v0[3] = 1.0f;
		v0 = node->localTrans().toMatrix4() * v0;
		FloatVector4	v( v0 );
		v = m * v;
		float	w = v[3];
		if ( w > 0.000001f ) {
			v = v / w;
			if ( v[2] >= -1.0f && v[2] <= 1.0f ) {
				v += FloatVector4( dx, dy, 0.0f, 0.0f );
				v = m.inverted() * ( v * w );
				if ( auto i = nif->getIndex( iBlock, "Translation" ); i.isValid() )
					nif->set<Vector3>( i, nif->get<Vector3>( i ) + Vector3( v - v0 ) );
			}
		}
	}
	if ( kbd( Key_Scale ) ) {
		if ( auto i = nif->getIndex( iBlock, "Scale" ); i.isValid() )
			nif->set<float>( i, nif->get<float>( i ) * float( std::exp2( dx + dy ) ) );
	}
	if ( kbd( Key_RotateXY ) || kbd( Key_RotateZ ) ) {
		if ( auto i = nif->getIndex( iBlock, "Rotation" ); i.isValid() ) {
			Matrix	m0 = scene->view.rotation;
			if ( auto p = node->parentNode(); p )
				m0 = m0 * p->worldTrans().rotation;
			Matrix	m = m0 * nif->get<Matrix>( i );
			Matrix	r;
			float	x = ( kbd( Key_RotateXY ) ? dy * -3.14159265f : 0.0f );
			float	y = ( kbd( Key_RotateXY ) ? dx * 3.14159265f : 0.0f );
			float	z = ( kbd( Key_RotateZ ) ? ( dx + dy ) * -3.14159265f : 0.0f );
			r.fromEuler( x, y, z );
			m = r * m;
			m = m0.inverted() * m;
			m.toEuler( x, y, z );
			m.fromEuler( x, y, z );
			nif->set<Matrix>( i, m );
		}
	}
}

const char * GLView::getGLErrorString( int err )
{
	switch ( err ) {
	case GL_NO_ERROR:
		return "No Error";
	case GL_INVALID_ENUM:
		return "GL_INVALID_ENUM";
	case GL_INVALID_VALUE:
		return "GL_INVALID_VALUE";
	case GL_INVALID_OPERATION:
		return "GL_INVALID_OPERATION";
	case GL_INVALID_FRAMEBUFFER_OPERATION:
		return "GL_INVALID_FRAMEBUFFER_OPERATION";
	case GL_OUT_OF_MEMORY:
		return "GL_OUT_OF_MEMORY";
	case GL_STACK_UNDERFLOW:
		return "GL_STACK_UNDERFLOW";
	case GL_STACK_OVERFLOW:
		return "GL_STACK_OVERFLOW";
	}
	return "Unknown OpenGL Error";
}

#include "features/vkframe/vkdirect_scene.inc"	// Wave 150C.2: pure-Vulkan direct Single-NIF / .BTO scene bridge
#include "features/vkframe/vkcell_scene.inc"	// Wave 150D.2: pure-Vulkan Cell View scene, G-buffer & near geometry bridge
