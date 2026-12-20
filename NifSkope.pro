###############################
## BUILD OPTIONS
###############################

*msvc* {
	TEMPLATE = vcapp
} else {
	TEMPLATE = app
}

TARGET   = FusionSkope

macx: {
	QMAKE_CC = clang
	QMAKE_CXX = clang++

	ICON = res/nifskope.icns
}

# Require Qt 6.4 or higher, or Qt 5.15
contains(QT_VERSION, ^5\\.15\\..*) {
	QT += xml opengl network widgets
	# C++ Standard Support
	CONFIG += c++2a
	DEFINES += QT_DISABLE_DEPRECATED_BEFORE=0x050F00 QLatin1StringView=QLatin1String
} else:contains(QT_VERSION, ^6\\.[0-3]\\..*) {
	message("Cannot build NifSkope with Qt version $${QT_VERSION}")
	error("Minimum required version is Qt 6.4")
} else {
	QT += xml opengl network widgets openglwidgets
	# C++ Standard Support
	CONFIG += c++20
	DEFINES += QT_DISABLE_DEPRECATED_BEFORE=0x060400
}

# Dependencies
CONFIG += qhull gli libfo76utils

# lane STARTSPEED1: Qt and the standard headers parsed once (src/ww_pch.h); qmake nopch=1 builds without it
!contains(nopch, 1) {
	CONFIG += precompile_header
	PRECOMPILED_HEADER = src/ww_pch.h
}

# Debug/Release options
contains(debug, 1) {
	CONFIG += debug
}
CONFIG(debug, debug|release) {
	# Debug Options
	BUILD = debug
	CONFIG += console
} else {
	# Release Options
	BUILD = release
	CONFIG -= console
	DEFINES += QT_NO_DEBUG_OUTPUT
}

#TRANSLATIONS += \
#	res/lang/NifSkope_de.ts \
#	res/lang/NifSkope_fr.ts

# Require explicit
DEFINES += \
	_USE_MATH_DEFINES \ # Define M_PI, etc. in cmath
	QT_NO_CAST_FROM_BYTEARRAY \ # QByteArray deprecations
	QT_NO_URL_CAST_FROM_STRING # QUrl deprecations

	# Useful for tracking down strings not using
	#	QObject::tr() for translations.
	# QT_NO_CAST_FROM_ASCII \
	# QT_NO_CAST_TO_ASCII


VISUALSTUDIO = false
*msvc* {
	######################################
	## Detect Visual Studio vs Qt Creator
	######################################
	#	Qt Creator = shadow build
	#	Visual Studio = no shadow build

	# Strips PWD (source) from OUT_PWD (build) to test if they are on the same path
	#	- contains() does not work
	#	- equals( PWD, $${OUT_PWD} ) is not sufficient
	REP = $$replace(OUT_PWD, $${PWD}, "")

	# Test if Build dir is outside Source dir
	#	if REP == OUT_PWD, not Visual Studio
	!equals( REP, $${OUT_PWD} ):VISUALSTUDIO = true
	unset(REP)

	# Set OUT_PWD to ./bin so that qmake doesn't clutter PWD
	#	Unfortunately w/ VS qmake still creates empty debug/release folders in PWD.
	#	They are never used but get auto-generated because of CONFIG += debug_and_release
	$$VISUALSTUDIO:OUT_PWD = $${_PRO_FILE_PWD_}/bin
}


###############################
## FUNCTIONS
###############################

include(NifSkope_functions.pri)


###############################
## MACROS
###############################

# NifSkope Version
VER = $$getVersion()
# NifSkope Revision
REVISION = $$getRevision()

# NIFSKOPE_VERSION macro
DEFINES += NIFSKOPE_VERSION=\\\"$${VER}\\\"

# NIFSKOPE_REVISION macro
!isEmpty(REVISION) {
	DEFINES += NIFSKOPE_REVISION=\\\"$${REVISION}\\\"
}

# Wild Wasteland Edition version.
#
# Deliberately NOT the same number as VER above. NIFSKOPE_VERSION is the
# upstream lineage (2.0.dev11) and NifSkope::migrateSettings compares against
# it to decide which registry keys to carry forward, so it has to keep tracking
# upstream rather than us. This is the number on the title bar and the About
# box; bump it here and both follow.
WW_VER = 0.3.5
DEFINES += WW_EDITION_VERSION=\\\"$${WW_VER}\\\"

# Loaded Havok animation clips in the Animation Manager dock (lane HKX3).
# src/ui/widgets/timeline.{cpp,h} guard every clip-shaped line with this,
# so the dock builds and behaves as before when it is not defined.
DEFINES += WW_HKXANIM_UI
# (lane HKXEDIT2) the animation workspace's Save goes through the canonical
# packfile layout (src/hkxfile, lane HKXEDIT1), so HKXPACK reads its annotation
# names; without the define the writer's own bytes are kept.
DEFINES += WW_HKXCLIP_CANON
# (lane HKXEDIT2) the Blocks-tab .hkx document (HkxModel) and the workspace edit one clip
DEFINES += WW_ANIMWS_HKXMODEL


###############################
## OUTPUT DIRECTORIES
###############################

# build_pass is necessary
# Otherwise it will create empty .moc, .ui, etc. dirs on the drive root
build_pass|!debug_and_release {
	win32:equals( VISUALSTUDIO, true ) {
		# Visual Studio
		DESTDIR = $${_PRO_FILE_PWD_}/bin/$${BUILD}
		# INTERMEDIATE FILES
		INTERMEDIATE = $${DESTDIR}/../GeneratedFiles/$${BUILD}
	} else {
		# Qt Creator
		DESTDIR = $${OUT_PWD}/$${BUILD}
		# INTERMEDIATE FILES
		INTERMEDIATE = $${DESTDIR}/../GeneratedFiles/
	}

	UI_DIR = $${INTERMEDIATE}/.ui
	MOC_DIR = $${INTERMEDIATE}/.moc
	RCC_DIR = $${INTERMEDIATE}/.qrc
	OBJECTS_DIR = $${INTERMEDIATE}/.obj
}

###############################
## TARGETS
###############################

include(NifSkope_targets.pri)


###############################
## PROJECT SCOPES
###############################

INCLUDEPATH += src lib

HEADERS += \
	src/data/nifitem.h \
	src/data/nifitemcache.h \
	src/data/niftypes.h \
	src/data/nifvalue.h \
	src/gl/BSMesh.h \
	src/gl/bsshape.h \
	src/gl/controllers.h \
	src/features/particles/psyslive.h \
	src/gl/glcontext.hpp \
	src/gl/glcontroller.h \
	src/gl/glmarker.h \
	src/gl/glmesh.h \
	src/gl/glnode.h \
	src/features/particles/glparticles.h \
	src/gl/glproperty.h \
	src/gl/glscene.h \
	src/gl/glshape.h \
	src/gl/gltex.h \
	src/gl/wwleafcov.h \
	src/gl/wwalphacov.h \
	src/gl/wwfxcov.h \
	src/gl/gltools.h \
	src/gl/hknpdecode.h \
	src/hkxanim.h \
	src/gltfexport.h \
	src/gltfexportnif.h \
	src/gltfexportcell.h \
	src/gltfexportopts.h \
	src/gltfexportchar.h \
	src/gltfexportdialog.h \
	src/bodybuild.h \
	src/bodybuildpanel.h \
	src/morphcycle.h \
	src/gltfimport.h \
	src/hkxplayback.h \
	src/hkxanimui.h \
	src/filestab.h \
	src/harnesswindow.h \
	src/hkxwrite.h \
	src/hkxclipedit.h \
	src/animdopesheet.h \
	src/animworkspace.h \
	src/hkxfile.h \
	src/hkxmodel.h \
	src/physics/physicspreview.h \
	src/physics/ragdollsim.h \
	src/gl/hknpencode.h \
	src/gl/icontrollable.h \
	src/gl/renderer.h \
	src/gl/scenelighting.h \
	src/gl/lookdevstage.h \
	src/features/shadows/sunshadow.h \
	src/features/shadows/shadowset.h \
	src/features/sky/skyephem.h \
	src/features/sky/skyplace.h \
	src/features/sky/skyplacerun.h \
	src/features/sky/cellsunlit.h \
	src/features/weather/preciproof.h \
	src/features/weather/rainwetlaw.h \
	src/features/sky/skydisc.h \
	src/features/particles/fxparity.h \
	src/features/particles/fxparityrules.h \
	src/features/post/gametaa.h \
	src/features/post/taainputs.h \
	src/gl/campath.h \
	src/gl/celllights.h \
	src/features/lights/celllights_p.h \
	src/features/lights/lights.h \
	src/features/lights/cellcluster.h \
	src/features/lights/cellflickclock.h \
	src/features/lights/cellclustergl.h \
	src/features/lights/cellfxlit.h \
	src/gl/fxroomrule.h \
	src/features/post/celllensflare.h \
	src/features/weather/cellprecip.h \
	src/features/weather/precipmath.h \
	src/features/weather/precipspec.h \
	src/gl/progcachekeep.h \
	src/features/near/cellcull.h \
	src/features/near/cellpcmb.h \
	src/features/near/cellpcmbload.h \
	src/features/near/cellshadowocc.h \
	src/features/near/cellumbra.h \
	src/features/water/cellwater.h \
	src/features/water/endlesssea.h \
	src/features/water/cellocean.h \
	src/features/water/oceanspectrum.h \
	src/features/gi/cellwatergi.h \
	src/features/water/cellwaterinfo.h \
	src/features/water/cellunderwater.h \
	src/gl/cellgrass.h \
	src/features/post/cellpost.h \
	src/features/exposure/cellhdr.h \
	src/features/exposure/exposure.h \
	src/features/exposure/physunits.h \
	src/features/near/cellvrs.h \
	src/features/particles/cellfxres.h \
	src/features/post/cellbloom.h \
	src/features/vkframe/vkframe.h \
	src/features/vkframe/vkframegraph.h \
	src/features/vkframe/vkpresent.h \
	src/features/post/cellfogbloom.h \
	src/features/sky/atmosphere.h \
	src/features/clouds/cloudmap.h \
	src/features/weather/weatherrecx.h \
	src/features/weather/wxoverride.h \
	src/features/weather/weatherrecxmath.h \
	src/features/weather/weathergen.h \
	src/features/clouds/cloudnoise.h \
	src/features/clouds/cloudvol.h \
	src/features/clouds/cloudshadow.h \
	src/features/clouds/cloudshadowmath.h \
	src/features/clouds/cloudfusionlaw.h \
	src/features/clouds/cloudfly.h \
	src/features/clouds/cloudflymath.h \
	src/features/clouds/cloudvolmath.h \
	src/features/clouds/cloudrecx14math.h \
	src/features/sky/atmomath.h \
	src/features/gi/cellprobeview.h \
	src/features/gi/cellvolumeview.h \
	src/features/reflections/cellssr.h \
	src/features/reflections/cellreflprobe.h \
	src/features/reflections/cellreflcam.h \
	src/features/gi/cellssgi.h \
	src/features/gi/cellssgiplan.h \
	src/features/shadows/contactlines.h \
	src/features/lights/celllampshadow.h \
	src/features/lights/lightmeas.h \
	src/features/overlays/debugview.h \
	src/gl/celllooks.h \
	src/features/lights/cellnifxlights.h \
	src/features/ao/cellaodecalgl.h \
	src/features/air/cellvolair.h \
	src/features/air/airlampatlas.h \
	src/gl/fogterrain.h \
	src/features/shared/cellpasstime.h \
	src/features/shared/wwtelemetry.h \
	src/features/ao/ao.h \
	src/gl/geokeepclock.h \
	src/gl/streamtexpool.h \
	src/gl/texgrave.h \
	src/features/near/cellqueue.h \
	src/features/near/celldrawpacket.h \
	src/features/near/cellbindless.h \
	src/features/near/cellbindlesspool.h \
	src/features/near/cellbindlessreopen.h \
	src/features/near/cellgpucull.h \
	src/features/far-lod/cellfarinst.h \
	src/features/far-ground/cellfarground.h \
	src/features/far-ground/cellfgsched.h \
	src/gl/cellunits.h \
	src/ui/scenewindow.h \
	src/ui/scenewxrows.h \
	src/ui/livepanel.h \
	src/ui/proximityscrollbar.h \
	src/features/far-lod/impostordraw.h \
	src/features/far-lod/impostoroct.h \
	src/features/far-lod/impostorcard.h \
	src/features/far-lod/impostorchunk.h \
	src/features/far-lod/impostorpreviewtest.h \
	src/io/material.h \
	src/io/pbrmfile.h \
	src/io/pbrmresolve.h \
	src/io/nifxfile.h \
	src/features/lights/nifxlights.h \
	src/features/far-lod/lodmfile.h \
	src/features/far-lod/lodvfile.h \
	src/features/far-lod/loddecal.h \
	src/features/far-ground/terrainpreview.h \
	src/io/MeshFile.h \
	src/io/nifstream.h \
	src/lib/importex/3ds.h \
	src/lib/nvtristripwrapper.h \
	src/lib/qhull.h \
	src/model/basemodel.h \
	src/model/kfmmodel.h \
	src/model/nifmodel.h \
	src/model/nifproxymodel.h \
	src/model/undocommands.h \
	src/spells/animationsetup.h \
	src/spells/blocks.h \
	src/spells/mesh.h \
	src/spells/misc.h \
	src/spells/normaltransfer.h \
	src/spells/sanitize.h \
	src/spells/simplify.h \
	src/spells/skeleton.h \
	src/spells/stringpalette.h \
	src/spells/tangentspace.h \
	src/spells/texture.h \
	src/spells/transform.h \
	src/ui/widgets/colorwheel.h \
	src/ui/widgets/ddspreview.h \
	src/ui/widgets/filebrowser.h \
	src/ui/widgets/fileselect.h \
	src/ui/widgets/floatedit.h \
	src/ui/widgets/floatslider.h \
	src/ui/widgets/groupbox.h \
	src/ui/widgets/inspect.h \
	src/ui/widgets/lightingwidget.h \
	src/ui/widgets/nifcheckboxlist.h \
	src/ui/widgets/physicspanel.h \
	src/ui/widgets/nifeditors.h \
	src/ui/widgets/nifview.h \
	src/ui/widgets/refrbrowser.h \
	src/ui/widgets/timeline.h \
	src/ui/widgets/timeline_p.h \
	src/ui/widgets/quickfavourites.h \
	src/ui/widgets/spellpalette.h \
	src/ui/widgets/uvedit.h \
	src/ui/widgets/valueedit.h \
	src/ui/widgets/wwnumberfield.h \
	src/ui/widgets/xmlcheck.h \
	src/ui/about_dialog.h \
	src/ui/opencellcatalog.h \
	src/ui/opencelldialog.h \
	src/ui/opencellmenu.h \
	src/ui/cellshowpanel.h \
	src/ui/cellpresettable.h \
	src/ui/widgets/wwdropdown.h \
	src/ui/checkablemessagebox.h \
	src/ui/settingsdialog.h \
	src/ui/settingspane.h \
	src/xml/nifexpr.h \
	src/xml/xmlconfig.h \
	src/animgraph.h \
	src/features/gi/bakegeom.h \
	src/bsamodel.h \
	src/freezeanim.h \
	src/gamemanager.h \
	src/glview.h \
	src/loadingscreen.h \
	src/message.h \
	src/nifcli.h \
	src/nifmerge.h \
	src/nifskope.h \
	src/wwswitch.h \
	src/shortcutregistry.h \
	src/skeletontools.h \
	src/starterscene.h \
	src/features/far-ground/btdterrain.h \
	src/esmdata.h \
	src/features/water/esmwater.h \
	src/features/weather/esmweather.h \
	src/recx.h \
	src/features/far-lod/lodgen.h \
	src/features/far-lod/lodgenao.h \
	src/features/far-lod/lodgenchunkpass.h \
	src/features/far-lod/lodgengpu.h \
	src/features/far-lod/lodgenloadorder.h \
	src/features/far-lod/lodbfile.h \
	src/features/far-lod/lodgenlayout.h \
	src/features/far-lod/lodgenparallel.h \
	src/nifparsestress.h \
	src/features/far-lod/lodtfile.h \
	src/features/far-lod/lodofile.h \
	src/features/far-lod/lodhfile.h \
	src/features/far-lod/lodoccluder.h \
	src/features/far-lod/lodhorizon.h \
	src/features/far-lod/lodpagepool.h \
	src/features/far-lod/lodmegabuffer.h \
	src/features/far-lod/lodpolish.h \
	src/features/far-lod/lodladdercache.h \
	src/features/far-lod/lodmeshlet.h \
	src/features/far-lod/lodcdlod.h \
	src/features/far-lod/lodmiptail.h \
	src/features/far-lod/lodenvprobe.h \
	src/features/far-lod/lodsdf.h \
	src/features/far-lod/loddep.h \
	src/features/far-lod/lodgdeflate.h \
	src/features/far-lod/lodpak.h \
	src/features/far-lod/lodbundle.h \
	src/features/far-lod/lodfarsweep.h \
	src/features/vkframe/vkhlodcull.h \
	src/features/far-lod/lodifile.h \
	src/features/far-lod/lodpfile.h \
	src/features/far-lod/lodpplace.h \
	src/features/far-lod/lodpbake.h \
	src/cellpick.h \
	src/cellclick.h \
	src/cellground.h \
	src/cellsplat.h \
	src/cellidentity.h \
	src/cellpanel.h \
	src/cellpicktest.h \
	src/cellview.h \
	src/features/far-lod/cellfarlod.h \
	src/cellmodpick.h \
	src/cellmodpickbox.h \
	src/cellmodsource.h \
	src/features/far-lod/cellfarvanilla.h \
	src/features/far-lod/cellfarhide.h \
	src/features/far-lod/treeladder.h \
	src/features/far-lod/lodpreview.h \
	src/cellmesh.h \
	src/cellspeed.h \
	src/cellstream.h \
	src/cellstreamrule.h \
	src/cellstreamtex.h \
	src/cellspawn.h \
	src/cellcambounds.h \
	src/celltexahead.h \
	src/wwhwuse.h \
	src/cellmodelahead.h \
	src/features/gi/probealbedo.h \
	src/features/gi/probebake.h \
	src/features/gi/pgi_format.h \
	src/features/gi/pgiwrite.h \
	src/features/gi/probefar.h \
	src/features/gi/probeincr.h \
	src/features/gi/probebvh.h \
	src/features/gi/bakert.h \
	src/features/gi/rtddgi.h \
	src/features/reflections/reflcensus.h \
	src/features/reflections/reflcensuscli.h \
	src/features/gi/rtddgimath.h \
	src/features/gi/rtddgi/rtddgi_gpu.h \
	src/features/gi/rtddgicell.h \
	src/features/gi/rttraceset.h \
	src/features/gi/rtfartrace.h \
	src/features/gi/rttracesetrule.h \
	src/features/air/airzone.h \
	src/features/air/airzonemath.h \
	src/features/air/airzonepanel.h \
	src/io/espwrite.h \
	src/cellsurface.h \
	src/celledit.h \
	src/celleditpanel.h \
	src/features/air/cellairzone.h \
	src/features/gi/probemask.h \
	src/features/gi/probeemit.h \
	src/features/gi/probegi.h \
	src/features/gi/probegifine.h \
	src/features/gi/proberelight.h \
	src/features/far-lod/farlight.h \
	src/features/far-lod/farlightmap.h \
	src/features/gi/proberooms.h \
	src/features/gi/probevolcheck.h \
	src/features/gi/probevolfine.h \
	src/features/gi/roomfitbatch.h \
	src/features/gi/probevolumes.h \
	src/features/gi/probevolumesgi.h \
	src/features/gi/probesky.h \
	src/celldoorlive.h \
	src/cellworldanim.h \
	src/features/gi/probeplace.h \
	src/cellrefs.h \
	src/cellactor.h \
	src/cellweapon.h \
	src/cellcable.h \
	src/celldecal.h \
	src/features/ao/aovolume.h \
	src/features/ao/cellaodecal.h \
	src/esmplaced.h \
	src/cellworkspace.h \
	src/cellfavorites.h \
	src/cellfavoritespanel.h \
	src/features/far-lod/lodinative.h \
	src/features/far-lod/lodhnative.h \
	src/features/far-lod/lodhinspector.h \
	src/features/far-lod/lodtsheets.h \
	src/features/far-lod/lodgenaggregate.h \
	src/features/far-lod/hlodremesh.h \
	src/nativeemit.h \
	src/nearlib.h \
	src/features/far-lod/watermark.h \
	src/features/far-lod/watermarkpanel.h \
	src/features/far-lod/watercurves.h \
	src/features/far-lod/waterwindow.h \
	src/wwfullscreen.h \
	src/rdccapture.h \
	src/nifsnapshot.h \
	src/qt5compat.hpp \
	src/spellbook.h \
	src/wwflagsummary.h \
	src/ui/wwglyphs.h \
	src/wwcollisionlibrary.h \
	src/wwlibrary.h \
	src/wwskin.h \
	src/wwsharedread.h \
	src/version.h \
	lib/coacd.h \
	lib/dds.h \
	lib/dxgiformat.h \
	lib/json.hpp \
	lib/meshlet.h \
	lib/meshoptimizer/src/meshoptimizer.h \
	lib/xatlas/xatlas.h \
	lib/stb_image.h \
	lib/stb_image_write.h \
	lib/tiny_gltf.h \
	lib/xxhash.h

SOURCES += \
	src/data/nifitem.cpp \
	src/data/niftypes.cpp \
	src/data/nifvalue.cpp \
	src/gl/BSMesh.cpp \
	src/gl/bsshape.cpp \
	src/gl/controllers.cpp \
	src/gl/glcontext.cpp \
	src/gl/glcontroller.cpp \
	src/gl/glmarker.cpp \
	src/gl/glmesh.cpp \
	src/gl/glnode.cpp \
	src/features/particles/glparticles.cpp \
	src/gl/glproperty.cpp \
	src/gl/glscene.cpp \
	src/gl/glshape.cpp \
	src/gl/gltex.cpp \
	src/gl/gltexloaders.cpp \
	src/gl/gltools.cpp \
	src/gl/hknpdecode.cpp \
	src/hkxanim.cpp \
	src/gltfexport.cpp \
	src/gltfexportnif.cpp \
	src/gltfexportcell.cpp \
	src/gltfexportopts.cpp \
	src/gltfexportchar.cpp \
	src/gltfexportdialog.cpp \
	src/gltfexportdialogtest.cpp \
	src/bodybuild.cpp \
	src/bodybuildpanel.cpp \
	src/gltfimport.cpp \
	src/hkxplayback.cpp \
	src/hkxwrite.cpp \
	src/hkxfile.cpp \
	src/hkxmodel.cpp \
	src/hkxmodeltest.cpp \
	src/hkxplaybacktest.cpp \
	src/morphcycle.cpp \
	src/morphcyctest.cpp \
	src/skeloverlaytest.cpp \
	src/hkxanimui.cpp \
	src/hkxanimuitest.cpp \
	src/hkxclipedit.cpp \
	src/animdopesheet.cpp \
	src/animworkspace.cpp \
	src/animworkspacetest.cpp \
	src/filestab.cpp \
	src/filestabtest.cpp \
	src/archlocktest.cpp \
	src/rescantest.cpp \
	src/harnesswindow.cpp \
	src/uialigntest.cpp \
	src/viewfulltest.cpp \
	src/wwfullscreen.cpp \
	src/features/far-lod/wateruitest.cpp \
	src/features/far-lod/wateruitest_lod.cpp \
	src/physics/physicspreview.cpp \
	src/physics/ragdollsim.cpp \
	src/gl/hknpencode.cpp \
	src/gl/renderer.cpp \
	src/features/far-lod/impostordraw.cpp \
	src/features/far-lod/impostoroct.cpp \
	src/features/far-lod/impostorcard.cpp \
	src/features/far-lod/impostorchunk.cpp \
	src/features/far-lod/impostorpreviewtest.cpp \
	src/features/lights/lightanglestest.cpp \
	src/scenetest.cpp \
	src/gl/scenelighting.cpp \
	src/gl/lookdevstage.cpp \
	src/features/shadows/sunshadow.cpp \
	src/features/shadows/shadowset.cpp \
	src/features/particles/fxparity.cpp \
	src/features/post/gametaa.cpp \
	src/features/post/taainputs.cpp \
	src/gl/campath.cpp \
	src/gl/celllights.cpp \
	src/features/lights/celllamps.cpp \
	src/features/lights/cellcluster.cpp \
	src/features/lights/cellclustergl.cpp \
	src/features/lights/cellfxlit.cpp \
	src/features/post/celllensflare.cpp \
	src/features/overlays/overlays.cpp \
	src/features/weather/cellprecip.cpp \
	src/features/near/cellcull.cpp \
	src/features/near/cellpcmbload.cpp \
	src/features/far-lod/cellfarinst.cpp \
	src/features/far-ground/cellfarground.cpp \
	src/features/near/cellumbra.cpp \
	src/features/near/cellumbradepth.cpp \
	src/features/water/cellwater.cpp \
	src/features/water/endlesssea.cpp \
	src/features/water/esmwater.cpp \
	src/features/water/cellocean.cpp \
	src/features/water/cellwaterinfo.cpp \
	src/features/water/cellunderwater.cpp \
	src/gl/cellgrass.cpp \
	src/features/post/cellpost.cpp \
	src/features/exposure/cellhdr.cpp \
	src/features/exposure/exposure.cpp \
	src/features/exposure/physunits.cpp \
	src/features/near/cellvrs.cpp \
	src/features/particles/cellfxres.cpp \
	src/features/particles/particlepreroll.cpp \
	src/features/post/cellbloom.cpp \
	src/features/vkframe/vkframe.cpp \
	src/features/vkframe/vkpresent.cpp \
	src/features/post/cellfogbloom.cpp \
	src/features/sky/atmosphere.cpp \
	src/features/clouds/cloudmap.cpp \
	src/features/weather/weatherrecx.cpp \
	src/features/weather/wxoverride.cpp \
	src/features/sky/skyplacerun.cpp \
	src/features/clouds/cloudvol.cpp \
	src/features/clouds/cloudshadow.cpp \
	src/features/clouds/cloudfly.cpp \
	src/features/gi/cellprobeview.cpp \
	src/features/gi/cellvolumeview.cpp \
	src/features/reflections/cellssr.cpp \
	src/features/reflections/cellreflprobe.cpp \
	src/features/gi/cellssgi.cpp \
	src/features/lights/celllampshadow.cpp \
	src/features/lights/lightmeas.cpp \
	src/features/overlays/debugview.cpp \
	src/gl/celllooks.cpp \
	src/features/lights/cellnifxlights.cpp \
	src/features/ao/cellaodecalgl.cpp \
	src/features/air/cellvolair.cpp \
	src/features/air/airlampatlas.cpp \
	src/features/air/volpartdump.cpp \
	src/gl/fogterrain.cpp \
	src/features/shared/cellpasstime.cpp \
	src/features/shared/wwtelemetry.cpp \
	src/features/ao/ao.cpp \
	src/features/ao/aomenu.cpp \
	src/features/near/cellqueue.cpp \
	src/features/near/celldrawpacket.cpp \
	src/features/near/cellbindless.cpp \
	src/features/near/cellgpucull.cpp \
	src/ui/scenewindow.cpp \
	src/ui/scenewxrows.cpp \
	src/ui/livepanel.cpp \
	src/ui/proximityscrollbar.cpp \
	src/io/materialfile.cpp \
	src/io/pbrmfile.cpp \
	src/io/pbrmresolve.cpp \
	src/io/nifxfile.cpp \
	src/features/lights/nifxlights.cpp \
	src/features/far-lod/lodmfile.cpp \
	src/features/far-lod/lodvfile.cpp \
	src/features/far-lod/loddecal.cpp \
	src/features/far-ground/terrainpreview.cpp \
	src/io/MeshFile.cpp \
	src/io/nifstream.cpp \
	src/lib/importex/3ds.cpp \
	src/lib/importex/importex.cpp \
	src/lib/importex/obj.cpp \
	src/lib/importex/col.cpp \
	src/lib/importex/gltf.cpp \
	src/lib/importex/gltfanim.cpp \
	src/lib/nvtristripwrapper.cpp \
	src/lib/qhull.cpp \
	src/model/basemodel.cpp \
	src/model/kfmmodel.cpp \
	src/model/nifdelegate.cpp \
	src/model/nifmodel.cpp \
	src/model/nifextfiles.cpp \
	src/model/nifproxymodel.cpp \
	src/model/undocommands.cpp \
	src/spells/animation.cpp \
	src/spells/animationsetup.cpp \
	src/spells/blocks.cpp \
	src/spells/bounds.cpp \
	src/spells/meshtools.cpp \
	src/spells/collisiontools.cpp \
	src/spells/riggingtools.cpp \
	src/spells/color.cpp \
	src/spells/fileextract.cpp \
	src/spells/filerename.cpp \
	src/spells/flags.cpp \
	src/spells/fo3only.cpp \
	src/spells/havok.cpp \
	src/spells/headerstring.cpp \
	src/spells/light.cpp \
	src/spells/materialedit.cpp \
	src/spells/mesh.cpp \
	src/spells/meshfilecopy.cpp \
	src/spells/misc.cpp \
	src/spells/moppcode.cpp \
	src/spells/morphctrl.cpp \
	src/spells/normals.cpp \
	src/spells/normaltransfer.cpp \
	src/spells/optimize.cpp \
	src/spells/sanitize.cpp \
	src/spells/sfmatexport.cpp \
	src/spells/simplify.cpp \
	src/spells/skeleton.cpp \
	src/spells/stringpalette.cpp \
	src/spells/strippify.cpp \
	src/spells/tangentspace.cpp \
	src/spells/texture.cpp \
	src/spells/transform.cpp \
	src/ui/widgets/colorwheel.cpp \
	src/ui/widgets/ddspreview.cpp \
	src/ui/widgets/filebrowser.cpp \
	src/ui/widgets/fileselect.cpp \
	src/ui/widgets/floatedit.cpp \
	src/ui/widgets/floatslider.cpp \
	src/ui/widgets/groupbox.cpp \
	src/ui/widgets/inspect.cpp \
	src/ui/widgets/lightingwidget.cpp \
	src/ui/widgets/physicspanel.cpp \
	src/ui/widgets/nifcheckboxlist.cpp \
	src/ui/widgets/nifeditors.cpp \
	src/ui/widgets/nifview.cpp \
	src/ui/widgets/refrbrowser.cpp \
	src/ui/widgets/timeline.cpp \
	src/ui/widgets/timelineviews.cpp \
	src/ui/widgets/timelineedit.cpp \
	src/ui/widgets/quickfavourites.cpp \
	src/ui/widgets/spellpalette.cpp \
	src/ui/widgets/uvedit.cpp \
	src/ui/widgets/valueedit.cpp \
	src/ui/widgets/wwnumberfield.cpp \
	src/ui/widgets/xmlcheck.cpp \
	src/ui/about_dialog.cpp \
	src/ui/opencellcatalog.cpp \
	src/ui/opencelldialog.cpp \
	src/ui/opencellmenu.cpp \
	src/ui/opencellfallback.cpp \
	src/ui/cellshowpanel.cpp \
	src/ui/widgets/wwdropdown.cpp \
	src/ui/checkablemessagebox.cpp \
	src/ui/settingsdialog.cpp \
	src/ui/settingspane.cpp \
	src/ui/settingsshortcuts.cpp \
	src/xml/kfmxml.cpp \
	src/xml/nifexpr.cpp \
	src/xml/nifxml.cpp \
	src/animgraph.cpp \
	src/features/gi/bakegeom.cpp \
	src/bsamodel.cpp \
	src/freezeanim.cpp \
	src/gamemanager.cpp \
	src/glview.cpp \
	src/loadingscreen.cpp \
	src/main.cpp \
	src/message.cpp \
	src/nifcli.cpp \
	src/nifmerge.cpp \
	src/nifskope.cpp \
	src/wwswitch.cpp \
	src/posetools.cpp \
	src/nifskope_ui.cpp \
	src/shortcutregistry.cpp \
	src/skeletontools.cpp \
	src/unfucktools.cpp \
	src/starterscene.cpp \
	src/features/far-ground/btdterrain.cpp \
	src/esmdata.cpp \
	src/features/weather/esmweather.cpp \
	src/recx.cpp \
	src/recxmodroots.cpp \
	src/features/far-lod/lodgen.cpp 	src/features/far-lod/lodgenmanager.cpp 	src/features/far-lod/lodtfile.cpp \
	src/features/far-lod/lodgenchunkpass.cpp \
	src/features/far-lod/lodgengpu.cpp \
	src/features/far-lod/lodgenloadorder.cpp \
	src/features/far-lod/lodbfile.cpp \
	src/features/far-lod/lodgenlayout.cpp \
	src/features/far-lod/lodgenparallel.cpp \
	src/nifparsestress.cpp \
	src/features/far-lod/lodofile.cpp \
	src/features/far-lod/lodhfile.cpp \
	src/features/far-lod/lodoccluder.cpp \
	src/features/far-lod/lodhorizon.cpp \
	src/features/far-lod/lodpagepool.cpp \
	src/features/far-lod/lodmegabuffer.cpp \
	src/features/far-lod/lodpolish.cpp \
	src/features/far-lod/lodladdercache.cpp \
	src/features/far-lod/lodmeshlet.cpp \
	src/features/far-lod/lodcdlod.cpp \
	src/features/far-lod/lodmiptail.cpp \
	src/features/far-lod/lodenvprobe.cpp \
	src/features/far-lod/lodsdf.cpp \
	src/features/far-lod/loddep.cpp \
	src/features/far-lod/lodgdeflate.cpp \
	src/features/far-lod/lodpak.cpp \
	src/features/far-lod/lodbundle.cpp \
	src/features/far-lod/lodfarsweep.cpp \
	src/features/vkframe/vkhlodcull.cpp \
	src/features/far-lod/lodifile.cpp \
	src/features/far-lod/lodpfile.cpp \
	src/features/far-lod/lodpplace.cpp \
	src/features/far-lod/lodpfixture.cpp \
	src/features/far-lod/lodpbake.cpp \
	src/cellpick.cpp \
	src/cellclick.cpp \
	src/cellground.cpp \
	src/cellsplat.cpp \
	src/cellidentity.cpp \
	src/cellpanel.cpp \
	src/cellpicktest.cpp \
	src/cellview.cpp \
	src/features/far-lod/cellfarlod.cpp \
	src/cellmodpick.cpp \
	src/cellmodpickbox.cpp \
	src/cellmodpicktest.cpp \
	src/cellmodsource.cpp \
	src/features/far-lod/cellfarvanilla.cpp \
	src/features/far-lod/cellfarhide.cpp \
	src/features/far-lod/lodpreview.cpp \
	src/cellmesh.cpp \
	src/cellspeed.cpp \
	src/cellstream.cpp \
	src/cellspawn.cpp \
	src/cellcambounds.cpp \
	src/cellstreamwalk.cpp \
	src/wwsharedread.cpp \
	src/celltexahead.cpp \
	src/wwhwuse.cpp \
	src/cellmodelahead.cpp \
	src/features/gi/probealbedo.cpp \
	src/features/gi/probebake.cpp \
	src/features/gi/pgiwrite.cpp \
	src/features/gi/bakert.cpp \
	src/features/gi/rtddgi.cpp \
	src/features/reflections/reflcensuscli.cpp \
	src/features/gi/rtddgicell.cpp \
	src/features/gi/rttraceset.cpp \
	src/features/gi/rtfartrace.cpp \
	src/features/air/airzone.cpp \
	src/features/air/airzonepanel.cpp \
	src/io/espwrite.cpp \
	src/cellsurface.cpp \
	src/celledit.cpp \
	src/celleditpanel.cpp \
	src/io/espwritecli.cpp \
	src/io/espwritegates.cpp \
	src/io/espwriteroundtrip.cpp \
	src/features/air/cellairzone.cpp \
	src/features/gi/probegi.cpp \
	src/features/gi/probegifine.cpp \
	src/features/gi/proberelight.cpp \
	src/features/far-lod/farlight.cpp \
	src/features/far-lod/farlightmap.cpp \
	src/features/gi/proberooms.cpp \
	src/features/gi/probevolcheck.cpp \
	src/features/gi/probevolfine.cpp \
	src/features/gi/probevolumes.cpp \
	src/features/gi/probevolumesgi.cpp \
	src/features/gi/probesky.cpp \
	src/celldoorlive.cpp \
	src/cellworldanim.cpp \
	src/features/gi/probefar.cpp \
	src/features/gi/probeincr.cpp \
	src/features/gi/probeplace.cpp \
	src/cellrefs.cpp \
	src/cellactor.cpp \
	src/cellweapon.cpp \
	src/cellcable.cpp \
	src/celldecal.cpp \
	src/features/ao/aovolume.cpp \
	src/features/ao/cellaodecal.cpp \
	src/esmplaced.cpp \
	src/cellworkspace.cpp \
	src/cellfavorites.cpp \
	src/cellfavoritespanel.cpp \
	src/cellworkspacetest.cpp \
	src/cellcensustest.cpp \
	src/features/far-lod/lodinative.cpp \
	src/features/far-lod/lodhnative.cpp \
	src/features/far-lod/lodhinspector.cpp \
	src/features/far-lod/lodtsheets.cpp \
	src/features/far-lod/lodgenaggregate.cpp \
	src/features/far-lod/hlodremesh.cpp \
	src/nativeemit.cpp \
	src/nearlib.cpp \
	src/features/far-lod/watermark.cpp \
	src/features/far-lod/watermarkpanel.cpp \
	src/features/far-lod/watercurves.cpp \
	src/features/far-lod/waterwindow.cpp \
	src/rdccapture.cpp \
	src/skeletonops.cpp \
	src/uvtools.cpp \
	src/spellbook.cpp \
	src/version.cpp \
	lib/meshlet.cpp \
	lib/meshoptimizer/src/clusterizer.cpp \
	lib/xatlas/xatlas.cpp \
	lib/meshoptimizer/src/meshletutils.cpp \
	lib/meshoptimizer/src/simplifier.cpp \
	lib/meshoptimizer/src/spatialorder.cpp \
	lib/meshoptimizer/src/stripifier.cpp \
	lib/meshoptimizer/src/vcacheoptimizer.cpp \
	lib/meshoptimizer/src/vfetchoptimizer.cpp \
	lib/meshoptimizer/src/indexanalyzer.cpp \
	lib/meshoptimizer/src/partition.cpp \
	lib/coacd.cpp

RESOURCES += \
	res/nifskope.qrc

FORMS += \
	src/ui/about_dialog.ui \
	src/ui/checkablemessagebox.ui \
	src/ui/nifskope.ui \
	src/ui/settingsdialog.ui \
	src/ui/settingsgeneral.ui \
	src/ui/settingsrender.ui \
	src/ui/settingsresources.ui \
	src/ui/widgets/lightingwidget.ui


###############################
## DEPENDENCY SCOPES
###############################

qhull {
    !*msvc*:QMAKE_CFLAGS += -Ilib/qhull/src
    !*msvc*:QMAKE_CXXFLAGS += -Ilib/qhull/src
    else:INCLUDEPATH += lib/qhull/src
    HEADERS += $$files($$PWD/lib/qhull/src/libqhull/*.h, false)
}

gli {
    !*msvc*:QMAKE_CXXFLAGS += -isystem lib/gli/gli -isystem lib/gli/external
    else:INCLUDEPATH += lib/gli/gli lib/gli/external
    HEADERS += $$files($$PWD/lib/gli/gli/*.hpp, true)
    HEADERS += $$files($$PWD/lib/gli/gli/*.inl, true)
    HEADERS += $$files($$PWD/lib/gli/external/glm/*.hpp, true)
    HEADERS += $$files($$PWD/lib/gli/external/glm/*.inl, true)
}

libfo76utils {
    !*msvc*:QMAKE_CXXFLAGS += -Ilib/libfo76utils/src
    else:INCLUDEPATH += lib/libfo76utils/src
    HEADERS += $$files($$PWD/lib/libfo76utils/src/*.h, false)
    HEADERS += $$files($$PWD/lib/libfo76utils/src/*.hpp, false)
    SOURCES += $$PWD/lib/libfo76utils/src/bits.c
    SOURCES += $$PWD/lib/libfo76utils/src/bptc-tables.c
    SOURCES += $$PWD/lib/libfo76utils/src/decompress-bptc.c
    SOURCES += $$PWD/lib/libfo76utils/src/decompress-bptc-float.c
    SOURCES += $$PWD/lib/libfo76utils/src/ba2file.cpp
    SOURCES += $$PWD/lib/libfo76utils/src/btdfile.cpp
    SOURCES += $$PWD/lib/libfo76utils/src/bsmatcdb.cpp
    SOURCES += $$PWD/lib/libfo76utils/src/bsrefl.cpp
    SOURCES += $$PWD/lib/libfo76utils/src/common.cpp
    # SOURCES += $$PWD/lib/libfo76utils/src/courb24.cpp
    SOURCES += $$PWD/lib/libfo76utils/src/ddstxt16.cpp
    # SOURCES += $$PWD/lib/libfo76utils/src/downsamp.cpp
    SOURCES += $$PWD/lib/libfo76utils/src/esmfile.cpp
    SOURCES += $$PWD/lib/libfo76utils/src/filebuf.cpp
    SOURCES += $$PWD/lib/libfo76utils/src/jsonread.cpp
    SOURCES += $$PWD/lib/libfo76utils/src/matcomps.cpp
    SOURCES += $$PWD/lib/libfo76utils/src/material.cpp
    SOURCES += $$PWD/lib/libfo76utils/src/mat_dump.cpp
    SOURCES += $$PWD/lib/libfo76utils/src/mat_json.cpp
    SOURCES += $$PWD/lib/libfo76utils/src/mat_list.cpp
    SOURCES += $$PWD/lib/libfo76utils/src/pbr_lut.cpp
    SOURCES += $$PWD/lib/libfo76utils/src/sfcube2.cpp
    SOURCES += $$PWD/lib/libfo76utils/src/zlib.cpp
}

###############################
## COMPILER SCOPES
###############################

QMAKE_CXXFLAGS_RELEASE -= -O
QMAKE_CXXFLAGS_RELEASE -= -O1
QMAKE_CXXFLAGS_RELEASE -= -O2

win32 {
	RC_FILE = res/icon.rc
	DEFINES += EDIT_ON_ACTIVATE
}

# MSVC
#  Both Visual Studio and Qt Creator
#  Required: msvc2013 or higher
*msvc* {

	# Grab _MSC_VER from the mkspecs that Qt was compiled with
	#	e.g. VS2015 = 1900, VS2017 = 1910
	_MSC_VER = $$find(QMAKE_COMPILER_DEFINES, "_MSC_VER")
	_MSC_VER = $$split(_MSC_VER, =)
	_MSC_VER = $$member(_MSC_VER, 1)

	# Reject unsupported MSVC versions
	!isEmpty(_MSC_VER):lessThan(_MSC_VER, 1900) {
		error("NifSkope only supports MSVC 2015 or later. If this is too prohibitive you may use Qt Creator with MinGW.")
	}

	# So VCProj Filters do not flatten headers/source
	CONFIG -= flat

	# COMPILER FLAGS

	#  Optimization flags
	QMAKE_CXXFLAGS_RELEASE *= -O2
	#  Multithreaded compiling for Visual Studio
	QMAKE_CXXFLAGS += -MP

	# Standards conformance to match GCC and clang
	!isEmpty(_MSC_VER):greaterThan(_MSC_VER, 1900) {
		QMAKE_CXXFLAGS += /permissive- /std:c++20
	}

	# LINKER FLAGS

	#  Relocate .lib and .exp files to keep release dir clean
	QMAKE_LFLAGS += /IMPLIB:$$syspath($${INTERMEDIATE}/NifSkope.lib)

	#  PDB location
	QMAKE_LFLAGS_DEBUG += /PDB:$$syspath($${INTERMEDIATE}/nifskope.pdb)
}


# MinGW, GCC, Clang
#  Recommended: GCC 13+
*-g++|*-clang {

	# COMPILER FLAGS

	# C++ Standard Support
	QMAKE_CXXFLAGS *= -std=c++20

	# Optimization and debugging flags
	QMAKE_CXXFLAGS -= -O0
	QMAKE_CXXFLAGS -= -O1
	QMAKE_CXXFLAGS -= -O2
	QMAKE_CXXFLAGS -= -g
	CONFIG(debug, debug|release) {
		QMAKE_CXXFLAGS *= -Og -ggdb
	} else {
		QMAKE_CXXFLAGS *= -O3
	}
	contains(QMAKE_HOST.arch, x86_64) {
		contains(noavx, 1) {
		} else:contains(nof16c, 1) {
			QMAKE_CXXFLAGS *= -march=sandybridge
		} else:contains(noavx2, 1) {
			QMAKE_CXXFLAGS *= -march=sandybridge -mf16c
		} else {
			QMAKE_CXXFLAGS *= -march=haswell
		}
		QMAKE_CXXFLAGS *= -mtune=generic
	}

	# LAND-REV (FIXPACK1): no link-time stamp in the PE header, so two builds of
	# one commit (a lane worktree's gated exe, main's deployed exe) are the same
	# bytes. ld stamps TimeDateStamp + CheckSum by default; nothing reads them.
	win32:QMAKE_LFLAGS *= -Wl,--no-insert-timestamp
}

win32 {
    # GL libs for Qt 5.5+; GDI supplies desktop pixel sampling for the
    # cross-application color eyedropper.
    # -lpsapi: GetProcessMemoryInfo, behind the bake census line's peak
    # working set (lane BAKEPERF1, 2026-09-11)
    LIBS += -lopengl32 -lgdi32 -lpsapi -lwinmm -ldwmapi -lzstd
}

macx {
	LIBS += -framework CoreFoundation
	QMAKE_CXXFLAGS *= -DGL_SILENCE_DEPRECATION=1
}


# Pre/Post Link in build_pass only
build_pass|!debug_and_release {

###############################
## QMAKE_PRE_LINK
###############################

	# Find `sed` command
	SED = $$getSed()

	!isEmpty(SED) {
		# README.md is GENERATED - edit build/README.md.in, not README.md, or
		# the next link silently reverts you.
		# @VERSION@   -> build/VERSION   (the upstream lineage, 2.0.dev11)
		# @WWVERSION@ -> WW_VER above    (this fork's edition number)
		QMAKE_PRE_LINK += $${SED} -e s/@VERSION@/$${VER}/ -e s/@WWVERSION@/$${WW_VER}/ $${PWD}/build/README.md.in > $${PWD}/README.md $$nt
	}

	# The title-bar build rev is written at LINK time, not qmake time. The
	# NIFSKOPE_REVISION define is baked when qmake runs, so after incremental
	# builds the title named a commit the binary was not - which had the user
	# judging a fixed feature through what the stale stamp said was a newer
	# build. main.cpp prefers this file and falls back to the define.
	QMAKE_PRE_LINK += git -C $${PWD} rev-parse --short HEAD > $${DESTDIR}/build_rev.txt $$nt


###############################
## QMAKE_POST_LINK
###############################

	XML += \
		build/nif.xml \
		build/docsys/kfmxml/kfm.xml \
		res/hkx_annotation_vocabulary.txt

	# The Havok class database is not shipped: each user builds it from their own
	# Fallout4.exe (python tools/hkclassdb_extract.py --exe <Fallout4.exe>).
	# Copy it beside the exe only when it has been made.
	exists(res/hkclasses_fo4.json): XML += res/hkclasses_fo4.json

	QSS += \
		res/style.qss

	#LANG += \
	#	res/lang

	SHADERS += \
		res/shaders

	# Shipped alongside the exe, renamed .md -> .txt by copyFiles below.
	# Paths are repo-relative: the plan/reference docs live under docs/.
	READMES += \
		CHANGELOG.md \
		LICENSE.md \
		README.md \
		WW_FEATURES.md \
		docs/README_GLTF.md \
		docs/TROUBLESHOOTING.md \
		docs/CLI.md

	copyDirs( $$SHADERS, shaders )
	# lane WEATHERRECX1: the data this program used to ship in res/Data (the weathers' .recx, the fog, precipitation and
	# moon textures) lives in the MO2 mod "Fusion Shaders - Assets" (src/recx.h wwAssetsModRoot); nothing is copied
	#copyDirs( $$LANG, lang )
	copyFiles( $$XML $$QSS res/qt.conf )

	# Copy Readmes and rename to TXT
	copyFiles( $$READMES,,,, md:txt )

	win32:!static {
		# Copy DLLs to build dir
		copyFiles( $$QtBins(),, true )

		platforms += \
			$$[QT_INSTALL_PLUGINS]/platforms/qminimal$${DLLEXT} \
			$$[QT_INSTALL_PLUGINS]/platforms/qwindows$${DLLEXT}
		
		imageformats += \
			$$[QT_INSTALL_PLUGINS]/imageformats/qjpeg$${DLLEXT} \
			$$[QT_INSTALL_PLUGINS]/imageformats/qwebp$${DLLEXT}

		contains(QT_VERSION, ^5\\..*) {
			styles += \
				$$[QT_INSTALL_PLUGINS]/styles/qwindowsvistastyle$${DLLEXT}
		} else {
			styles += \
				$$[QT_INSTALL_PLUGINS]/styles/qmodernwindowsstyle$${DLLEXT}
		}

		copyFiles( $$platforms, platforms, true )
		copyFiles( $$imageformats, imageformats, true )
		copyFiles( $$styles, styles, true )
	}

} # end build_pass


# Build Messages
# (Add `buildMessages` to CONFIG to use)
buildMessages:build_pass|buildMessages:!debug_and_release {
	CONFIG(debug, debug|release) {
		message("Debug Mode")
	} CONFIG(release, release|debug) {
		message("Release Mode")
	}

	message(mkspec _______ $$QMAKESPEC)
	message(cxxflags _____ $$QMAKE_CXXFLAGS)
	message(arch _________ $$QMAKE_TARGET.arch)
	message(src __________ $$PWD)
	message(build ________ $$OUT_PWD)
	message(Qt binaries __ $$[QT_INSTALL_BINS])

	build_pass:equals( VISUALSTUDIO, true ) {
		message(Visual Studio __ Yes)
	}

	#message($$CONFIG)
}

# vim: set filetype=config :
