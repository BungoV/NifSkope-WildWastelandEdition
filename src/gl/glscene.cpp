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

#include "glscene.h"
#include "wwswitch.h"	// lane TESTDRIVER1: the WW_* switch store
#include "cellspeed.h"

#include "hkxplayback.h"

#include "gl/renderer.h"
#include "features/exposure/cellhdr.h"
#include "features/water/cellwater.h"	// lane WATER1
#include "gl/celllights.h"	// lane GLOWHAZE1: wwCellFxRed
#include "gl/gltex.h"
#include "gl/glcontroller.h"
#include "gl/controllers.h"
#include "gl/glmesh.h"
#include "gl/bsshape.h"
#include "gl/BSMesh.h"
#include "features/particles/glparticles.h"
#include "gl/gltex.h"
#include "model/nifmodel.h"
#include "glview.h"
#include "nifskope.h"

#include <QAction>
#include <QOpenGLContext>
#include "features/shared/cellpasstime.h"	// lane PERF1
#include "features/near/cellvrs.h"	// lane VRS1
#include "features/particles/cellfxres.h"	// lane FXRES1
#include "features/far-lod/cellfarlod.h"	// MODULES1 part 27: the far cards before the sorted pass
#include "features/near/cellqueue.h"	// lane GPUDRIVEN1
#include "features/near/cellgpucull.h"	// lane GPUDRIVEN1 step B
#include "features/post/taainputs.h"	// lane TAAINPUTS1
#include "features/near/cellbindless.h"	// lane VKOBJ5: WwBl::vkShadeOn (fxDepth shared)
#include "features/vkframe/vkpresent.h"	// lane VKOBJ5: WwVkPresent::sharedTarget
#include "features/vkframe/vkedovl.h"	// Wave 150B.2: pure-Vulkan 3D editor overlays
#include "features/far-ground/cellfarground.h"	// lane VKFAR4: the far-ground tiles' batch flush

#include <QOpenGLFunctions>
#include <QCoreApplication>
#include <QFile>
#include <QSettings>
#include <QTextStream>

#include <algorithm>
#include <cstdio>


//! \file glscene.cpp %Scene management

Scene::Scene( TexCache * texcache, QObject * parent ) :
	QObject( parent )
{
	refreshCollisionOnlySetting();
	// HKX2: the loaded-animation list lives as long as the scene does.
	hkx = new HkxPlayback( this );
	currentBlock = currentIndex = QModelIndex();
	selecting = 0;
	animate = true;
	defaultSkeletonRoot = -1;

	time = 0.0;
	sceneBoundsValid = timeBoundsValid = false;

	textures = texcache;

	options = ( DoLighting | DoTexturing | DoMultisampling | DoBlending | DoVertexColors | DoSpecular | DoGlow
				| DoCubeMapping | DoDiffuse | DoNormalMap | DoVertexAlpha | DoParallax | DoMaterialTint
				| DoDetailTextures | DoGloss );

	lodLevel = Level0;

	visMode = VisNone;

	selMode = SelObject;

	// Startup Defaults

	QSettings settings;
	settings.beginGroup( "Settings/Render/General/Startup Defaults" );

	if ( settings.value( "Show Axes", true ).toBool() )
		options |= ShowAxes;
	if ( settings.value( "Show Grid", true ).toBool() )
		options |= ShowGrid;
	if ( settings.value( "Show Collision" ).toBool() )
		options |= ShowCollision;
	if ( settings.value( "Show Constraints" ).toBool() )
		options |= ShowConstraints;
	if ( settings.value( "Show Markers" ).toBool() )
		options |= ShowMarkers;
	if ( settings.value( "Show Nodes" ).toBool() )
		options |= ShowNodes;
	if ( settings.value( "Show Hidden" ).toBool() )
		options |= ShowHidden;
	if ( settings.value( "Do Skinning", true ).toBool() )
		options |= DoSkinning;
	if ( settings.value( "Do Error Color", true ).toBool() )
		options |= DoErrorColor;

	settings.endGroup();

	currentGLColor = FloatVector4( 0.0f );
	currentGLLineWidth = 1.0f;
	currentGLPointSize = 1.0f;
	currentModelViewMatrix = modelViewMatrixStack;

	updateSettings( settings );
}

Scene::~Scene()
{
	// a borrowed renderer belongs to another Scene; deleting it here would take
	// the primary's shader state down with this document
	if ( renderer && !rendererBorrowed )
		delete renderer;
	delete hkx;
	hkx = nullptr;
}

void Scene::setOpenGLContext( QOpenGLContext * context )
{
	if ( renderer || !context )
		return;
	renderer = new Renderer( context );
	rendererBorrowed = false;
}

void Scene::borrowRenderer( Renderer * shared )
{
	if ( renderer && !rendererBorrowed )
		delete renderer;
	renderer = shared;
	rendererBorrowed = true;
}

void Scene::setPureProjection( const Matrix4 & m )
{
	std::memcpy( &( pureProjectionMatrix[0][0] ), m.data(), sizeof( FloatVector4 ) * 4 );
	hasPureProjection = true;
}

const FloatVector4 * Scene::activeProjection() const
{
	if ( renderer && renderer->globalUniforms )
		return renderer->globalUniforms->projectionMatrix;
	if ( hasPureProjection )
		return pureProjectionMatrix;
	return nullptr;
}

void Scene::updateShaders()
{
	if ( renderer )
		renderer->updateShaders();
}

void Scene::updateSettings( QSettings & settings )
{
	settings.beginGroup( "Settings/Render/Colors/" );

	// Blender-matched grid brightness: majors read clearly, the finest decade
	// level stays faintly visible (it carries alpha * (1 - fade), so the base
	// alpha must not be too low). Values saved with any earlier default
	// migrate to the tuned one.
	QColor gridQC = settings.value( "Grid Color", QColor( 100, 100, 100, 128 ) ).value<QColor>();
	if ( gridQC == QColor( 99, 99, 99, 204 ) || gridQC == QColor( 150, 150, 150, 235 )
		|| gridQC == QColor( 80, 80, 80, 115 ) )
		gridQC = QColor( 100, 100, 100, 128 );
	gridColor = FloatVector4( Color4( gridQC ) );
	highlightColor = FloatVector4( Color4( settings.value( "Highlight", QColor( 255, 255, 0 ) ).value<QColor>() ) );
	wireframeColor = FloatVector4( Color4( settings.value( "Wireframe", QColor( 0, 255, 0 ) ).value<QColor>() ) );

	settings.endGroup();

	int	tmp = settings.value( "Settings/Render/General/Default Skeleton Root", -1 ).toInt();
	defaultSkeletonRoot = std::int16_t( std::clamp< int >( tmp, -1, 32767 ) );

	tmp = settings.value( "Settings/Render/General/Bound Sphere Quality", 4 ).toInt();
	boundSphereQuality = (unsigned char) std::clamp< int >( tmp, 2, 42 );
}

void Scene::clear( [[maybe_unused]] bool flushTextures )
{
	nodes.clear();
	properties.clear();
	roots.clear();
	shapes.clear();

	animGroups.clear();
	animTags.clear();
	animCycle.clear();

	// HKX2: the nodes are about to be deleted, so every clip's binding goes with
	// them. The clips themselves are kept and re-bound by Scene::make().
	if ( hkx )
		hkx->onSceneCleared();

	// Viewport state keyed by BLOCK NUMBER. Nothing else resets it, so without
	// this the previous document's hide / solo / rest-pose set is re-applied to
	// whatever blocks happen to carry those numbers in the file just loaded.
	hiddenNodes.clear();
	ghostNodes.clear();
	hiddenTris.clear();
	soloNode = -1;
	restPoseBlock = -1;

	//if ( flushTextures )
	textures->flush();
	if ( renderer )
		renderer->flushCache();

	sceneBoundsValid = timeBoundsValid = false;
	transformDirty = true;

	nifModel = nullptr;
}

void Scene::update( const NifModel * nif, const QModelIndex & index )
{
	if ( !nif )
		return;

	nifModel = nif;

	if ( index.isValid() ) {
		QModelIndex block = nif->getBlockIndex( index );
		if ( !block.isValid() )
			return;

		for ( Property * prop : properties )
			prop->update( nif, block );

		for ( Node * node : nodes.list() )
			node->update( nif, block );
	} else {
		properties.validate();
		nodes.validate();

		for ( Property * p : properties )
			p->update( nif, p->index() );

		for ( Node * n : nodes.list() )
			n->update( nif, n->index() );

		roots.clear();
		for ( const auto link : nif->getRootLinks() ) {
			QModelIndex iBlock = nif->getBlockIndex( link );
			if ( iBlock.isValid() ) {
				Node * node = getNode( nif, iBlock );
				if ( node ) {
					node->makeParent( 0 );
					roots.add( node );
				}
			}
		}
	}

	timeBoundsValid = false;
	transformDirty = true;
}

void Scene::updateSceneOptions( bool checked )
{
	Q_UNUSED( checked );

	QAction * action = qobject_cast<QAction *>(sender());
	if ( action ) {
		options ^= SceneOptions( action->data().toInt() );
		emit sceneUpdated();
	}
}

void Scene::updateSceneOptionsGroup( QAction * action )
{
	if ( !action )
		return;

	options ^= SceneOptions( action->data().toInt() );
	emit sceneUpdated();
}

void Scene::updateSelectMode( QAction * action )
{
	if ( !action )
		return;

	selMode = SelMode( action->data().toInt() );
	emit sceneUpdated();
}

void Scene::updateLodLevel( int level )
{
	if ( Game::GameManager::get_game( nifModel ) != Game::STARFIELD )
		level = std::min( level, 2 );
	lodLevel = LodLevel( level );

	for ( Shape * s : shapes )
		s->updateLodLevel();
}

void Scene::make( NifModel * nif, bool flushTextures )
{
	CellSpeed::Acc speedAcc( "scene made from the document (Scene::make)" );   // lane SPEED1
	clear( flushTextures );

	if ( !nif )
		return;

	update( nif, QModelIndex() );

	// HKX2: a different NIF is open, so every loaded clip goes back into the
	// animations list and the active one is re-bound against THESE nodes.
	if ( hkx )
		hkx->onSceneRebuilt();

	if ( !animGroups.contains( animGroup ) ) {
		if ( animGroups.isEmpty() )
			animGroup = QString();
		else
			animGroup = animGroups.first();
	}

	setSequence( animGroup );
}

Node * Scene::findNode( const NifModel * nif, const QModelIndex & iNode ) const
{
	if ( !nif || !iNode.isValid() )
		return nullptr;
	return nodes.get( iNode );
}

Node * Scene::getNode( const NifModel * nif, const QModelIndex & iNode )
{
	if ( !nif || !iNode.isValid() )
		return nullptr;

	Node * node = nodes.get( iNode );

	if ( node )
		return node;

	auto nodeName = nif->itemName(iNode);
	if ( nif->blockInherits( iNode, "NiNode" ) ) {
		if ( nodeName == "NiLODNode" )
			node = new LODNode( this, iNode );
		else if ( nodeName == "NiBillboardNode" )
			node = new BillboardNode( this, iNode );
		else
			node = new Node( this, iNode );
	} else if ( nodeName == "NiTriShape" || nodeName == "NiTriStrips" || nif->blockInherits( iNode, "NiTriBasedGeom" ) ) {
		node = new Mesh( this, iNode );
		shapes += static_cast<Shape *>(node);
	} else if ( nif->checkVersion( 0x14050000, 0 ) && nodeName == "NiMesh" ) {
		node = new Mesh( this, iNode );
	}
	//else if ( nif->blockInherits( iNode, "AParticleNode" ) || nif->blockInherits( iNode, "AParticleSystem" ) )
	else if ( nif->blockInherits( iNode, "NiParticles" ) ) {
		// ... where did AParticleSystem go?
		node = new Particles( this, iNode );
	} else if ( nif->blockInherits( iNode, "BSTriShape" ) ) {
		node = new BSShape( this, iNode );
		shapes += static_cast<Shape *>(node);
	} else if ( nif->blockInherits(iNode, "BSGeometry") ) {
		node = new BSMesh(this, iNode);
		shapes += static_cast<Shape*>(node);
	} else if ( nif->blockInherits( iNode, "NiAVObject" ) ) {
		if ( nodeName == "BSTreeNode" )
			node = new Node( this, iNode );
	}

	if ( node ) {
		nodes.add( node );
		node->update( nif, iNode );
	}

	return node;
}

Property * Scene::getProperty( const NifModel * nif, const QModelIndex & iProperty )
{
	Property * prop = properties.get( iProperty );
	if ( prop )
		return prop;

	prop = Property::create( this, nif, iProperty );
	if ( prop )
		properties.add( prop );
	return prop;
}

Property * Scene::getProperty( const NifModel * nif, const QModelIndex & iParentBlock, const QString & itemName, const QString & mustInherit )
{
	QModelIndex iPropertyBlock = nif->getBlockIndex( nif->getLink(iParentBlock, itemName) );
	if ( iPropertyBlock.isValid() && nif->blockInherits(iPropertyBlock, mustInherit) )
		return getProperty( nif, iPropertyBlock );
	return nullptr;
}

void Scene::setSequence( const QString & seqname )
{
	animGroup = seqname;
	transformDirty = true;

	// HKX2: a loaded clip is an entry in the same list as the NIF's own
	// sequences, so choosing one binds it and choosing anything else unbinds it
	// and restores the pose the rig was in.
	if ( hkx )
		hkx->setActive( seqname );

	for ( Node * node : nodes.list() ) {
		node->setSequence( seqname );
	}
	for ( Property * prop : properties ) {
		prop->setSequence( seqname );
	}

	timeBoundsValid = false;
}

void Scene::transform( const Transform & trans, float time )
{
	// The propagation below re-derives every node's world/view transform and
	// re-evaluates every controller — a pure function of (scene content,
	// camera, time, animate). A camera-idle repaint (selection change,
	// overlay update) used to pay the whole walk for an identical result;
	// skip it when nothing that feeds it has changed.
	if ( !transformDirty && lastViewValid && time == this->time
		&& animate == lastAnimateState
		&& trans.rotation == lastViewTrans.rotation
		&& trans.translation == lastViewTrans.translation
		&& trans.scale == lastViewTrans.scale ) {
		return;
	}
	transformDirty = false;
	lastViewValid = true;
	lastViewTrans = trans;
	lastAnimateState = animate;

	view = trans;
	this->time = time;

	transformCache.clear();

	for ( Property * prop : properties ) {
		prop->transform();
	}
	for ( Node * node : roots.list() ) {
		node->transform();
	}
	for ( Node * node : roots.list() ) {
		node->transformShapes();
	}

	sceneBoundsValid = false;

	// TODO: purge unused textures
}

bool Scene::collisionOnlySetting = false;

void Scene::refreshCollisionOnlySetting()
{
	QSettings collisionSettings;
	collisionOnlySetting = collisionSettings.value( "CollisionManager/CollisionOnly", false ).toBool();
}

void Scene::draw()
{
	const bool collisionOnly = collisionOnlySetting && hasOption( ShowCollision );
	if ( collisionOnly ) {
		const bool useVkOvl = ( WwVkPresent::viewFbo() != 0 && !selecting && !vkEdOvlActive && renderer && renderer->globalUniforms );
		if ( useVkOvl ) {
			WwVkPresent::edOvlBegin( &( renderer->globalUniforms->projectionMatrix[0][0] ), currentGLPointSize );
			vkEdOvlActive = true;
		}
		drawGrid();
		if ( useVkOvl ) {
			vkEdOvlActive = false;
			std::string ovlWhy;
			WwVkPresent::edOvlFlush( ovlWhy );
		}
	} else
		drawShapes();
	drawOverlays();
}

void Scene::drawOverlays()
{
	if ( !vkEdOvlActive ) {
		glDisable( GL_CULL_FACE );
		glDisable( GL_STENCIL_TEST );
		glDisable( GL_FRAMEBUFFER_SRGB );
	}

	if ( hasOption(ShowNodes) )
		drawNodes();
	if ( hasOption(ShowCollision) )
		drawHavok();
	if ( hasOption(ShowMarkers) )
		drawFurn();

	drawSelection();
}

bool Scene::grabRefractionSource()
{
	if ( !renderer )
		return false;
	auto fn = renderer->fn;

	GLint vp[4];
	glGetIntegerv( GL_VIEWPORT, vp );
	int w = vp[2], h = vp[3];
	if ( w < 1 || h < 1 )
		return false;

	GLint prevRead = 0, prevDraw = 0, prevActive = 0, prevTex = 0;
	fn->glGetIntegerv( GL_READ_FRAMEBUFFER_BINDING, &prevRead );
	fn->glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &prevDraw );
	fn->glGetIntegerv( GL_ACTIVE_TEXTURE, &prevActive );

	/* lane HDR1: a multisampled source resolves only into its own format, so the copy follows the frame:
	 * lane FRAMEFMT1: the cell's linear frame is RGBA16F by default (gl/cellhdr.cpp; red WW_FRAMEFMT1_RED=1: RGBA32F) */
	const GLenum fmt = wwCellHdrActive() ? GLenum( wwCellHdrColorFormat() ) : GLenum( GL_RGBA8 );
	/* lane PERFFIX3 (PERFRES1101 B water OPT 3): the second pass draws its water shapes one after another with nothing
	 * between them (drawDeferredShapes: decals, then every water, then the rest), so ONE copy at the first water of the
	 * pass holds the frame every later water would have copied, except where a later water reads pixels an earlier
	 * water wrote (a refraction offset across two bodies' edge, or one body seen through another): there it now reads the
	 * frame behind both. A full-frame 4x RGBA32F resolve each saved (~0.14-0.18 ms at 1920 x 1026). Red
	 * WW_CELL_WATER_REFR_RED=perdraw: a copy per water draw, as before. */
	WW_SWITCH_STATIC( bool, refrPerDraw, wwSwitchEcho( "water refraction copy red perdraw",
		wwEnv( "WW_CELL_WATER_REFR_RED" ).trimmed() == "perdraw" ) );
	const auto refrCensus = [&]( bool reused ) {
		( reused ? refrReuses : refrCopies )++;
		if ( ( refrCopies + refrReuses ) % 600 == 0 )
			std::fprintf( stderr, "water refraction: %lld copies, %lld reused (one copy a pass%s)\n", refrCopies,
				refrReuses, refrPerDraw ? "; RED perdraw" : "" );
	};
	if ( !refrPerDraw && refractionTexId && refrCopyPass == fxDepthPassNow && refrCopyFbo == prevDraw
		&& refractionTexW == w && refractionTexH == h && refractionTexFormat == fmt && refrCopyVp[0] == vp[0]
		&& refrCopyVp[1] == vp[1] && refrCopyVp[2] == vp[2] && refrCopyVp[3] == vp[3] ) {
		refrCensus( true );
		return true;
	}
	if ( !refractionTexId || refractionTexW != w || refractionTexH != h || refractionTexFormat != fmt ) {
		if ( !refractionTexId )
			fn->glGenTextures( 1, &refractionTexId );
		fn->glGetIntegerv( GL_TEXTURE_BINDING_2D, &prevTex );
		fn->glBindTexture( GL_TEXTURE_2D, refractionTexId );
		fn->glTexImage2D( GL_TEXTURE_2D, 0, GLint( fmt ), w, h, 0, GL_RGBA, fmt == GL_RGBA8 ? GL_UNSIGNED_BYTE : GL_FLOAT, nullptr );
		refractionTexFormat = fmt;
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		fn->glBindTexture( GL_TEXTURE_2D, GLuint( prevTex ) );
		if ( !refractionFbo )
			fn->glGenFramebuffers( 1, &refractionFbo );
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, refractionFbo );
		fn->glFramebufferTexture2D( GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, refractionTexId, 0 );
		refractionTexW = w;
		refractionTexH = h;
	} else {
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, refractionFbo );
	}

	// resolve-blit works from both multisampled and plain framebuffers
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( prevDraw ) );
	PassTime::subBegin( PassTime::WaterCopy );	// lane PERFFIX3
	fn->glBlitFramebuffer( vp[0], vp[1], vp[0] + w, vp[1] + h, 0, 0, w, h,
	                       GL_COLOR_BUFFER_BIT, GL_NEAREST );
	PassTime::subEnd( PassTime::WaterCopy );
	refrCopyPass = fxDepthPassNow;
	refrCopyFbo = prevDraw;
	std::copy( vp, vp + 4, refrCopyVp );
	refrCensus( false );

	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( prevRead ) );
	fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( prevDraw ) );
	fn->glActiveTexture( GLenum( prevActive ) );
	return true;
}

void Scene::drawShapes()
{
	NodeList secondPass;
	wwCellDrawProbe( this, QStringLiteral( "before the scene" ) );	// lane VOLAIR1 (gates only)
	PassTime::begin( PassTime::Opaque );	// lane PERF1
	const int wwGlZone = WwBl::glZoneSet( WwBl::ZoneOpaque );	// lane VKFLIGHT5: GL's draw calls here count as "gl opaque"
	wwCellVrsPass( this, false, true );	// lane VRS1: coarse shading where the last frame was flat
	wwSetupMemoArm( true );	// lane PERF1: one pass, one set of scene globals
	GpuDrivenB::cameraWalk( true );
	collectShapes( secondPass );
	GpuDrivenB::cameraWalk( false );
	wwSetupMemoArm( false );
	wwCellVrsPass( this, false, false );
	WwBl::glZoneSet( wwGlZone );
	PassTime::end( PassTime::Opaque );
	wwCellDrawProbe( this, QStringLiteral( "after the first pass" ) );
	wwCellFarLodEarly( this );	// MODULES1 part 27: the far cards under the smoke (paintGL arms it; no call unarmed)
	wwCellDrawProbe( this, QStringLiteral( "after the far cards" ) );
	const bool useVkOvl = ( WwVkPresent::viewFbo() != 0 && !selecting && !vkEdOvlActive && renderer && renderer->globalUniforms );
	if ( useVkOvl ) {
		WwVkPresent::edOvlBegin( &( renderer->globalUniforms->projectionMatrix[0][0] ), currentGLPointSize );
		vkEdOvlActive = true;
	}
	drawGrid();

	if ( !secondPass.list().isEmpty() )
		drawSelection(); // preserve the legacy highlight beneath transparency
	if ( useVkOvl ) {
		vkEdOvlActive = false;
		std::string ovlWhy;
		WwVkPresent::edOvlFlush( ovlWhy );
	}

	PassTime::begin( PassTime::Sorted );
	WwBl::glZoneSet( WwBl::ZoneSorted );
	wwCellVrsPass( this, true, true );	// lane VRS1: the stricter image
	wwSetupMemoArm( true );
	wwTaaInputsNoteBlended( this, secondPass.list() );	// lane TAAINPUTS1: the mask's shapes (no GL call)
	drawDeferredShapes( secondPass );
	wwSetupMemoArm( false );
	wwCellVrsPass( this, true, false );
	WwBl::glZoneSet( wwGlZone );
	PassTime::end( PassTime::Sorted );
	wwCellDrawProbe( this, QStringLiteral( "after the second pass" ) );
	PassTime::begin( PassTime::Effects );
	wwSetupMemoArm( true );
	drawShapeEffects();
	wwSetupMemoArm( false );
	PassTime::end( PassTime::Effects );
	wwCellDrawProbe( this, QStringLiteral( "after the shape effects" ) );
}

void Scene::collectShapes( NodeList & secondPass )
{
	pendingBolts.clear();

	if ( hasOption(DoBlending) ) {
		// lane GPUDRIVEN1: the walk fills the render queues, the flush draws them (gl/cellqueue.h)
		const bool queues = GpuDriven::mainBegin( this );
		for ( Node * node : roots.list() ) {
			node->drawShapes( &secondPass );
		}
		CellFarGround::vkFlush();	// lane VKFAR4: the far-ground tiles the walk queued, before the queues draw
		if ( queues )
			GpuDriven::mainFlush( this, &secondPass );
	} else {
		for ( Node * node : roots.list() ) {
			node->drawShapes();
		}
	}
	CellFarGround::vkFlush();
}

namespace WwVkPresent { void objCellCopiesStale(); }	// lane VKWATER3: the effect twins' copy of this depth (vkobjpipe.inc)

bool Scene::grabEffectDepth()
{
	if ( fxDepthPass != fxDepthPassNow ) {
		fxDepthPass = fxDepthPassNow;
		fxDepthState = 0;
	}
	if ( fxDepthState != 0 )
		return fxDepthState > 0;
	fxDepthState = -1;
	if ( !renderer )
		return false;
	auto fn = renderer->fn;

	GLint vp[4];
	glGetIntegerv( GL_VIEWPORT, vp );
	int w = vp[2], h = vp[3];
	if ( w < 1 || h < 1 )
		return false;

	GLint prevRead = 0, prevDraw = 0, prevTex = 0;
	fn->glGetIntegerv( GL_READ_FRAMEBUFFER_BINDING, &prevRead );
	fn->glGetIntegerv( GL_DRAW_FRAMEBUFFER_BINDING, &prevDraw );

	// a depth blit needs the destination in the source's own format: read it off the bound framebuffer
	GLint depthBits = 0, stencilBits = 0, compType = 0;
	const GLenum att = prevDraw ? GL_DEPTH_ATTACHMENT : GL_DEPTH;
	fn->glGetFramebufferAttachmentParameteriv( GL_DRAW_FRAMEBUFFER, att, GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE, &depthBits );
	fn->glGetFramebufferAttachmentParameteriv( GL_DRAW_FRAMEBUFFER, prevDraw ? GL_STENCIL_ATTACHMENT : GL_STENCIL,
		GL_FRAMEBUFFER_ATTACHMENT_STENCIL_SIZE, &stencilBits );
	fn->glGetFramebufferAttachmentParameteriv( GL_DRAW_FRAMEBUFFER, att, GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &compType );
	GLenum fmt = 0, pixFmt = GL_DEPTH_STENCIL, pixType = GL_UNSIGNED_INT_24_8;
	if ( compType == GL_FLOAT && depthBits == 32 ) {
		fmt = stencilBits ? GL_DEPTH32F_STENCIL8 : GL_DEPTH_COMPONENT32F;
		pixType = stencilBits ? GL_FLOAT_32_UNSIGNED_INT_24_8_REV : GL_FLOAT;
	} else if ( depthBits == 24 ) {
		fmt = stencilBits ? GL_DEPTH24_STENCIL8 : GL_DEPTH_COMPONENT24;
		pixType = stencilBits ? GL_UNSIGNED_INT_24_8 : GL_UNSIGNED_INT;
	} else if ( depthBits == 16 && !stencilBits ) {
		fmt = GL_DEPTH_COMPONENT16;
		pixType = GL_UNSIGNED_SHORT;
	}
	/* lane GATEFIX3: the cell view's linear frame keeps depth / stencil in a texture set to sample stencil (TONEMAP1);
	 * the query above then reads 0 depth bits and every soft effect lost its fade. Take the frame's own format. */
	if ( !fmt ) {
		const GLenum hf = GLenum( wwCellHdrDepthFormat( GLuint( prevDraw ) ) );
		if ( hf == GL_DEPTH24_STENCIL8 || hf == GL_DEPTH32F_STENCIL8 ) {
			fmt = hf;
			stencilBits = 8;
			pixType = hf == GL_DEPTH32F_STENCIL8 ? GL_FLOAT_32_UNSIGNED_INT_24_8_REV : GL_UNSIGNED_INT_24_8;
		}
	}
	if ( !stencilBits )
		pixFmt = GL_DEPTH_COMPONENT;
	if ( !fmt ) {
		static bool said = false;
		if ( !said )
			qWarning() << "lane EFX2: no soft effects, the framebuffer depth is" << depthBits << "bits," << stencilBits
				<< "stencil, type" << compType;
		said = true;
		return false;
	}

	while ( glGetError() != GL_NO_ERROR ) {}
	const bool vkOn = WwBl::vkShadeOn();
	if ( fxDepthRetry.due( w, h, fxDepthPassNow, fxDepthShared, fxDepthTexId != 0, fxDepthTexW, fxDepthTexH, vkOn ) ) {
		/* lane VKOBJ5: under WW_VKOBJ_SHADE a shared target (keyed &fxDepthTexId; GL blits into it as before): the
		 * particles' pixel twin on the present device samples it as fxDepth. Refused: GL's own texture, as before, and
		 * fxDepthRetry asks again on a size change or a few second passes later (the device may not be up yet). */
		const std::uintptr_t key = reinterpret_cast<std::uintptr_t>( &fxDepthTexId );
		unsigned shared = 0;
		std::string why;
		const bool asked = vkOn && fxDepthRetry.ask( w, h, fxDepthPassNow, fxDepthShared, fxDepthTexId != 0 );
		if ( asked && WwVkPresent::sharedTarget( key, 0, w, h, 1, unsigned( fmt ), shared, why ) && shared ) {
			if ( fxDepthTexId && !fxDepthShared )
				fn->glDeleteTextures( 1, &fxDepthTexId );
			fxDepthTexId = shared;
			fxDepthShared = true;
			if ( const int n = fxDepthRetry.granted() )
				qInfo() << "lane VKOBJ5: fxDepth shared target granted after" << n << "refusals";
		} else {
			if ( asked && fxDepthRetry.refused( w, h, fxDepthPassNow ) )
				qWarning() << "lane VKOBJ5: fxDepth shared target refused, GL's own texture until a retry:" << why.c_str();
			if ( fxDepthShared ) {
				WwVkPresent::sharedTargetDrop( key );
				fxDepthTexId = 0;
				fxDepthShared = false;
			}
		}
		if ( !fxDepthTexId )
			fn->glGenTextures( 1, &fxDepthTexId );
		fn->glGetIntegerv( GL_TEXTURE_BINDING_2D, &prevTex );
		fn->glBindTexture( GL_TEXTURE_2D, fxDepthTexId );
		if ( !fxDepthShared )
			fn->glTexImage2D( GL_TEXTURE_2D, 0, GLint( fmt ), w, h, 0, pixFmt, pixType, nullptr );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
		fn->glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE );
		if ( stencilBits )
			fn->glTexParameteri( GL_TEXTURE_2D, GL_DEPTH_STENCIL_TEXTURE_MODE, GL_DEPTH_COMPONENT );
		fn->glBindTexture( GL_TEXTURE_2D, GLuint( prevTex ) );
		if ( !fxDepthFbo )
			fn->glGenFramebuffers( 1, &fxDepthFbo );
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, fxDepthFbo );
		fn->glFramebufferTexture2D( GL_DRAW_FRAMEBUFFER, stencilBits ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT,
			GL_TEXTURE_2D, fxDepthTexId, 0 );
		fxDepthTexW = w;
		fxDepthTexH = h;
	} else {
		fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, fxDepthFbo );
	}
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( prevDraw ) );
	fn->glBlitFramebuffer( vp[0], vp[1], vp[0] + w, vp[1] + h, 0, 0, w, h, GL_DEPTH_BUFFER_BIT, GL_NEAREST );
	const GLenum err = glGetError();
	fn->glBindFramebuffer( GL_READ_FRAMEBUFFER, GLuint( prevRead ) );
	fn->glBindFramebuffer( GL_DRAW_FRAMEBUFFER, GLuint( prevDraw ) );
	if ( err != GL_NO_ERROR ) {
		static bool said = false;
		if ( !said )
			qWarning() << "lane EFX2: no soft effects, the depth blit failed with GL error" << err;
		said = true;
		return false;
	}
	fxDepthState = 1;
	WwVkPresent::objCellCopiesStale();	// a second pass's grab: the Vulkan effect twins copy it again
	return true;
}

void Scene::drawDeferredShapes( NodeList & secondPass )
{
	secondPass.alphaSort();
	++fxDepthPassNow;	// lane EFX2: the opaque depth is grabbed again at this pass's first Soft effect
	// lane FXRES1 (src/features/particles/cellfxres.h): the large Soft effects leave the order for the low-resolution layer
	const QVector<Node *> fxLayer = wwCellFxResSplit( secondPass.list() );
	auto inFxLayer = [&fxLayer]( Node * node ) { return !fxLayer.isEmpty() && fxLayer.contains( node ); };

	/* lane FXD1: with Cell lights on, the lighting shader's decals go first, as the game draws its decals before
	 * its sorted blended pass. A cell's welded buckets share one origin, so the depth sort above leaves them in
	 * bucket order, and a wall's blended decal drew over the haze card in front of it (dark marks in the haze). */
	auto isDecal = []( Node * node ) {
		Shape * s = dynamic_cast<Shape *>( node );
		return s && s->wwDecalDrawsFirst();
	};
	for ( Node * node : secondPass.list() ) {
		if ( isDecal( node ) )
			node->drawShapes();
	}
	/* lane WATER1: then the water (src/features/water/cellwater.h), as the game draws its water after the opaque frame and
	 * its decals and before the blended pass: the water refracts the bed, and the haze over it blends on top */
	auto isWater = [&isDecal]( Node * node ) {
		Shape * s = dynamic_cast<Shape *>( node );
		return s && !isDecal( node ) && s->wwWaterDraws();
	};
	bool waterDrew = false;
	{
		PassTime::Swap waterT( PassTime::Sorted, PassTime::Water );	// lane TIMING1: the sorted pass's water is the water zone's
		for ( Node * node : secondPass.list() ) {
			if ( isWater( node ) ) {
				PassTime::DrawCpuScope cpu( PassTime::CpuWater );	// lane PERFFIX3: the water's own timers
				PassTime::subBegin( PassTime::WaterDraw );
				node->drawShapes();
				PassTime::subEnd( PassTime::WaterDraw );
				waterDrew = true;
			}
		}
	}
	/* lane GLOWHAZE1: the water writes depth, and the soft fade of every effect after it must see that surface (a mist
	 * card standing in a river fades into it, no hard line at the waterline); the water itself read the depth before
	 * it drew. So the next Soft effect grabs the depth again. Red WW_CELL_FX_RED=prewater: the grab before the water. */
	if ( waterDrew && !( wwCellFxRed() & 16 ) )
		++fxDepthPassNow;

	// Particle systems are additive VFX: draw them after every other transparent
	// shape, including transparent shapes from other workspace documents.
	QVector<Node *> deferredParticles;
	for ( Node * node : secondPass.list() ) {
		if ( dynamic_cast<Particles *>( node ) )
			deferredParticles.append( node );
		else if ( !isDecal( node ) && !isWater( node ) && !inFxLayer( node ) )
			node->drawShapes();
	}
	wwCellFxResDraw( fxLayer );	// lane FXRES1: drawn and composited once, before the particles
	for ( Node * node : deferredParticles )
		node->drawShapes();
}

void Scene::drawShapeEffects()
{
	// additive procedural lightning goes last, over the transparent geometry
	for ( ProcLightningController * pl : pendingBolts )
		pl->drawPreview();
	pendingBolts.clear();
}

void Scene::drawGrid()
{
	// Draw the grid
	NifSkope *	w;
	/* TEMP DIAGNOSTIC (WW_GRID_TRACE): why does the grid skip drawing?
	 *
	 * ITS OWN VARIABLE, NOT WW_PERF_TEST, and that separation is the finding.
	 * This opens and appends to a file inside EVERY FRAME — so under the flag you
	 * reach for when something is slow, it made painting slow enough to be taken
	 * for the fault itself. "The perf log fills with drawGrid pairs" was read as a
	 * repaint storm; counting frames instead shows one or two per pump.
	 *
	 * (env read hoisted — this runs per frame)
	 */
	WW_SWITCH_STATIC( bool, wwPerfTest, wwEnvIsSet( "WW_GRID_TRACE" ) );
	if ( wwPerfTest ) {
		QFile f( QCoreApplication::applicationDirPath() + "/ww_perf_test.log" );
		if ( f.open( QIODevice::Append | QIODevice::Text ) )
			QTextStream( &f ) << "    [drawGrid: opts=0x" << QString::number( options, 16 )
				<< " showGrid=" << hasOption( ShowGrid )
				<< " model=" << ( nifModel != nullptr )
				<< " win=" << ( nifModel && dynamic_cast< NifSkope * >( nifModel->getWindow() ) != nullptr )
				<< "]\n";
	}
	if ( !hasOption(ShowGrid) || !nifModel || ( w = dynamic_cast< NifSkope * >( nifModel->getWindow() ) ) == nullptr )
		return;
	GLView *	v = w->getGLView();
	if ( !v )
		return;

	if ( !vkEdOvlActive ) {
		glDisable( GL_FRAMEBUFFER_SRGB );
		glEnable( GL_DEPTH_TEST );
		glDepthMask( GL_TRUE );
		glDepthFunc( GL_LESS );
	}

	FloatVector4	c0 = gridColor;
	FloatVector4	cX( 0.85f, 0.16f, 0.16f, 1.0f );
	FloatVector4	cY( 0.20f, 0.65f, 0.24f, 1.0f );
	FloatVector4	cZ( 0.20f, 0.38f, 0.85f, 1.0f );

	// Blender-style orthographic grid: align it to the current screen plane,
	// adapt spacing to zoom, anchor subdivisions to world zero, and place it
	// behind the scene so geometry cleanly occludes it instead of z-fighting.
	if ( !v->isPerspectiveProjection() ) {
		const GLView::ViewState axisView = v->axisAlignedViewState();
		if ( axisView == GLView::ViewDefault )
			return; // Blender hides the planar grid in arbitrary User Orthographic views.
		Transform gridTrans = view;
		gridTrans.rotation = Matrix();
		const QSize viewport = v->getSizeInPixels();
		const float halfH = std::max( v->orthographicHalfHeight(), v->scale() );
		const float halfW = halfH * float( std::max( viewport.width(), 1 ) )
			/ float( std::max( viewport.height(), 1 ) );
		const float worldPerPixel = ( halfH * 2.0f ) / float( std::max( viewport.height(), 1 ) );
		BoundSphere viewBounds = view * bounds();
		// mirror glProjection()'s clip-range bounds exactly: it extends them
		// by an origin sphere when Show Axes is on. Without this the plane
		// (pushed to 1.45x the radius) landed BEYOND the far plane in the
		// views where the origin sits nearer the camera than the model
		// (bottom/back/right), clipping the grid and axes wholesale.
		if ( hasOption( ShowAxes ) )
			viewBounds |= BoundSphere( view * Vector3(), v->axisMarkerRadius() );
		const float clipRadius = std::max( viewBounds.radius, 1024.0f * v->scale() );
		gridTrans.translation[2] = -( std::fabs( viewBounds.center[2] ) + clipRadius * 1.45f );

		FloatVector4 axisHorizontal = c0;
		FloatVector4 axisVertical = c0;
		switch ( axisView ) {
		case GLView::ViewTop:
		case GLView::ViewBottom:
			axisHorizontal = cX;
			axisVertical = cY;
			break;
		case GLView::ViewFront:
		case GLView::ViewBack:
			axisHorizontal = cX;
			axisVertical = cZ;
			break;
		case GLView::ViewLeft:
		case GLView::ViewRight:
			axisHorizontal = cY;
			axisVertical = cZ;
			break;
		default:
			break;
		}
		// near-pure, near-opaque axis colours (Blender's vivid red/green);
		// the old 50/50 blend with the grid grey muted them to invisibility
		axisHorizontal = ( axisHorizontal * 0.75f + c0 * 0.25f ).blendValues( c0, 0x08 );
		axisVertical = ( axisVertical * 0.75f + c0 * 0.25f ).blendValues( c0, 0x08 );
		axisHorizontal[3] = std::max( axisHorizontal[3], 0.9f );
		axisVertical[3] = std::max( axisVertical[3], 0.9f );
		loadModelViewMatrix( gridTrans );

		if ( !vkEdOvlActive ) {
			glEnable( GL_BLEND );
			glBlendFunc( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA );
			// the decade levels and the axis lines are COPLANAR: with GL_LESS the
			// first level to write depth suppressed every co-linear line drawn
			// after it (the strong mid/major levels and the red/green axes were
			// invisible, leaving only the faint fine level). LEQUAL lets the
			// intended alpha-over reinforcement and the axes draw on top.
			glDepthFunc( GL_LEQUAL );
		}

		// Blender-style decade crossfade: draw three power-of-ten grid levels
		// whose brightness fades with the sub-decade zoom position. Lines shared
		// between levels (every 10th, every 100th) are reinforced by alpha-over
		// blending, giving the fine/minor/major hierarchy with no popping as the
		// view crosses a decade boundary.
		const float anchorPx = 42.0f;	// screen spacing of the finest level at full fade-in
		const float logPos = std::log10( std::max( worldPerPixel * anchorPx, 1.0e-9f ) );
		const float baseExp = std::floor( logPos );
		float frac = logPos - baseExp;
		frac = frac * frac * ( 3.0f - 2.0f * frac );		// smoothstep easing
		const float fineStep = std::pow( 10.0f, baseExp );
		const float levelStep[3]  = { fineStep, fineStep * 10.0f, fineStep * 100.0f };
		const float levelAlpha[3] = { 1.0f - frac, 1.0f, frac };
		const float halfExtent = std::max( halfW, halfH ) * 1.15f;
		for ( int lv = 0; lv < 3; lv++ ) {
			if ( levelAlpha[lv] <= 0.02f )
				continue;
			const float st = levelStep[lv];
			const int nHalf = std::max( 1, int( std::ceil( halfExtent / st ) ) );
			const float cx = std::round( -view.translation[0] / st ) * st;
			const float cy = std::round( -view.translation[1] / st ) * st;
			FloatVector4 lc = c0;
			lc[3] = c0[3] * levelAlpha[lv];
			if ( !vkEdOvlActive )
				glEnable( GL_BLEND );
			drawGrid( float( nHalf ) * st, nHalf * 2, 1, lc, lc, lc,
				Vector3( cx, cy, 0.0f ), 0.0f );
		}

		// Axis lines through the world origin, opaque, over the faded grid.
		if ( !vkEdOvlActive )
			glEnable( GL_BLEND );
		setGLLineWidth( GLView::Settings::lineWidthGrid );
		{
			const float vcx = -view.translation[0];
			const float vcy = -view.translation[1];
			FloatVector4 * acol = nullptr;
			Vector3 * ap = allocateVertexAttr( 4, &acol );
			if ( ap ) {
				ap[0] = Vector3( vcx - halfExtent, 0.0f, 0.0f );
				ap[1] = Vector3( vcx + halfExtent, 0.0f, 0.0f );
				ap[2] = Vector3( 0.0f, vcy - halfExtent, 0.0f );
				ap[3] = Vector3( 0.0f, vcy + halfExtent, 0.0f );
				acol[0] = acol[1] = axisHorizontal;
				acol[2] = acol[3] = axisVertical;
				drawLines( ap, 4, acol );
			}
		}
		if ( !vkEdOvlActive ) {
			glDisable( GL_BLEND );
			glDepthFunc( GL_LESS );	// the grid's LEQUAL must not leak into later passes
		}
		return;
	}

	FloatVector4 c1 = cX;
	FloatVector4 c2 = cY;

	// Keep the grid "grounded" regardless of Up Axis
	Transform gridTrans = view;
	if ( v->cfg.upAxis != GLView::ZAxis ) {
		static const float	axisRotation[27] = {
			1.0f, 0.0f, 0.0f,  0.0f, 1.0f, 0.0f,  0.0f, 0.0f, 1.0f,		// Z
			0.0f, 1.0f, 0.0f,  0.0f, 0.0f, 1.0f,  1.0f, 0.0f, 0.0f,		// Y
			0.0f, 0.0f, 1.0f,  1.0f, 0.0f, 0.0f,  0.0f, 1.0f, 0.0f		// X
		};
		const float *	ap = axisRotation;
		if ( v->cfg.upAxis == GLView::YAxis ) {
			ap = ap + 9;
			c2 = c1;
			c1.shuffleValues( 0xC6 );	// 2, 1, 0, 3
		} else if ( v->cfg.upAxis == GLView::XAxis ) {
			ap = ap + 18;
			c1 = c2;
			c2.shuffleValues( 0xD8 );	// 0, 2, 1, 3
		}
		gridTrans.rotation = gridTrans.rotation * Matrix( ap );
	}
	// near-pure, near-opaque axis rows (Blender's vivid red/green)
	c1 = ( c1 * 0.75f + c0 * 0.25f ).blendValues( c0, 0x08 );
	c2 = ( c2 * 0.75f + c0 * 0.25f ).blendValues( c0, 0x08 );
	c1[3] = std::max( c1[3], 0.9f );
	c2[3] = std::max( c2[3], 0.9f );

	loadModelViewMatrix( gridTrans );

	// TODO: Configurable grid in Settings
	// 1024 game units, major lines every 128, minor lines every 64
	drawGrid( ( nifModel->getBSVersion() >= 170 ? 16.0f : 1024.0f ), 16, 2, c0, c1, c2 );
}

void Scene::drawNodes()
{
	for ( Node * node : roots.list() ) {
		node->draw();
	}
}

void Scene::drawHavok()
{
	for ( Node * node : roots.list() ) {
		node->drawHavok();
	}
}

void Scene::drawFurn()
{
	for ( Node * node : roots.list() ) {
		node->drawFurn();
	}
}

void Scene::drawSelection() const
{
	if ( selecting || cleanView )
		return; // do not render the selection when selecting (or in Clean View, lane VIEWFULL1)

	if ( editMode )
		return; // GLView draws its own vertex/edge/face selection overlay

	if ( objSelActive )
		return; // object-mode selection shows a GLView outline instead

	for ( Node * node : nodes.list() ) {
		node->drawSelection();
	}
}

BoundSphere Scene::bounds() const
{
	if ( !sceneBoundsValid ) {
		bndSphere = BoundSphere();
		for ( Node * node : nodes.list() ) {
			// lane FARLOD1: the far field is scenery, not the scene -- framing, zoom and the
			// near/far planes stay the loaded block's (glview reaches the far plane out on its own)
			if ( node->isVisible() && !node->getName().startsWith( QLatin1String( "FarLOD" ) ) )
				bndSphere |= node->bounds();
		}
		sceneBoundsValid = true;
	}

	return bndSphere;
}

void Scene::updateTimeBounds() const
{
	if ( !nodes.list().isEmpty() ) {
		tMin = +1000000000; tMax = -1000000000;
		for ( Node * node : nodes.list() ) {
			node->timeBounds( tMin, tMax );
		}
		for ( Property * prop : properties ) {
			prop->timeBounds( tMin, tMax );
		}
	} else {
		tMin = tMax = 0;
	}

	timeBoundsValid = true;
}

float Scene::timeMin() const
{
	if ( animTags.contains( animGroup ) ) {
		if ( animTags[ animGroup ].contains( "start" ) )
			return animTags[ animGroup ][ "start" ];
	}

	if ( !timeBoundsValid )
		updateTimeBounds();

	return ( tMin > tMax ? 0 : tMin );
}

float Scene::timeMax() const
{
	if ( animTags.contains( animGroup ) ) {
		if ( animTags[ animGroup ].contains( "end" ) )
			return animTags[ animGroup ][ "end" ];
	}

	if ( !timeBoundsValid )
		updateTimeBounds();

	return ( tMin > tMax ? 0 : tMax );
}

QString Scene::textStats()
{
	for ( Node * node : nodes.list() ) {
		if ( node->index() == currentBlock ) {
			return node->textStats();
		}
	}
	return QString();
}


Scene::TransformCache::TransformCache()
	: hashTable( nullptr ), hashMask( 0 ), numTransforms( 0 )
{
	rehashCache();
}

Scene::TransformCache::~TransformCache()
{
	delete[] hashTable;
}

const Transform * Scene::TransformCache::find( std::uint64_t key ) const
{
	std::uint64_t	h = 0xFFFFFFFFU;
	hashFunctionUInt64( h, key );
	const std::pair< Transform *, std::uint64_t > *	p = hashTable;
	std::uint32_t	m = hashMask;
	for ( size_t i = size_t( h & m ); p[i].first; i = ( i + 1 ) & m ) {
		if ( p[i].second == key ) [[likely]]
			return p[i].first;
	}
	return nullptr;
}

bool Scene::TransformCache::find( Transform *& valuePtr, std::uint64_t key )
{
	std::uint64_t	h = 0xFFFFFFFFU;
	hashFunctionUInt64( h, key );
	std::pair< Transform *, std::uint64_t > *	p = hashTable;
	std::uint32_t	m = hashMask;
	size_t	i = size_t( h & m );
	for ( ; p[i].first; i = ( i + 1 ) & m ) {
		if ( p[i].second == key ) [[likely]] {
			valuePtr = p[i].first;
			return true;
		}
	}

	Transform *	t = transformBuf.allocateObject< Transform >();
	p[i].first = t;
	p[i].second = key;
	valuePtr = t;
	numTransforms++;
	if ( ( size_t( numTransforms ) * 3 ) >= ( size_t( m ) * 2 ) ) [[unlikely]]
		rehashCache();

	return false;
}

void Scene::TransformCache::rehashCache()
{
	size_t	m = hashMask;
	while ( ( size_t( numTransforms ) * 3 ) >= ( m * 2 ) )
		m = ( m << 1 ) | 0x3F;
	size_t	n = m + 1;
	std::pair< Transform *, std::uint64_t > *	tmp = new std::pair< Transform *, std::uint64_t >[n]();
	if ( numTransforms > 0 ) {
		for ( size_t i = 0; i <= hashMask; i++ ) {
			if ( !hashTable[i].first )
				continue;
			std::uint64_t	h = 0xFFFFFFFFU;
			hashFunctionUInt64( h, hashTable[i].second );
			size_t	j = size_t( h & m );
			while ( tmp[j].first )
				j = ( j + 1 ) & m;
			tmp[j] = hashTable[i];
		}
	}
	delete[] hashTable;
	hashTable = tmp;
	hashMask = std::uint32_t( m );
}

void Scene::TransformCache::clear()
{
	delete[] hashTable;
	hashTable = nullptr;
	hashMask = 0;
	numTransforms = 0;
	transformBuf.clear();
	rehashCache();
}
