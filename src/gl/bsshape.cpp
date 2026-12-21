#include "bsshape.h"
#include "wwswitch.h"	// lane TESTDRIVER1: the WW_* switch store

#include "gl/celllights.h"
#include "features/near/cellbindless.h"	// lane BINDLESS2
#include "features/far-ground/cellfarground.h"
#include "features/lights/cellfxlit.h"
#include "features/water/cellwater.h"	// lane WATER1
#include "features/water/endlesssea.h"	// MODULES1 10b-6: the sheet's draw counter
#include "features/near/cellcull.h"	// lane SUNCELL1
#include "gl/celllooks.h"	// lane DECALS1: the Decal distance fade row
#include "features/air/cellvolair.h"	// lane VOLPART1: volumetric lit effect cards
#include "features/exposure/cellhdr.h"	// finalfix: blended draws single-sample outside the linear frame
#include "gl/celluniform.h"	// lane CELLUNI6: the draw's blend note
#include "features/shared/cellpasstime.h"	// lane PERF1
#include "features/near/cellqueue.h"	// lane GPUDRIVEN1: the main walks' render queues
#include "features/near/cellgpucull.h"	// lane GPUDRIVEN1 step B: the GPU cluster cull
#include "features/far-lod/cellfarinst.h"	// lane FARDRAW1: the instanced far rings
#include "features/near/celldrawpacket.h"	// lane BINDLESSMDI1: the follower tests
#include "gl/wwuploadcap.h"	// lane EMPTY240 R4-1: this draw may wait a paint for its mesh
#include "features/particles/cellfxres.h"
#include "gl/cellgrass.h"
#include "features/near/cellvrs.h"
#include "features/shadows/shadowset.h"
#include "cellsplat.h"
#include "features/far-lod/cellfarhide.h"	// lane FARHOLE2: far triangles inside a streamed near cell
#include "gl/glproperty.h"
#include "cellmesh.h"
#include "cellspeed.h"
#include "cellworldanim.h"	// lane FIREFX1: the copies' draw census
#include "gl/glnode.h"
#include "gl/glscene.h"
#include "gl/renderer.h"
#include "io/material.h"
#include "model/nifmodel.h"
#include "glview.h"
#include "features/far-lod/lodpreview.h"	// lane PERFLOAD1 P8: one far ring alone

void BSShape::updateImpl( const NifModel * nif, const QModelIndex & index )
{
	Shape::updateImpl( nif, index );

	if ( index == iBlock ) {
		isLOD = nif->isNiBlock( iBlock, "BSMeshLODTriShape" );
		if ( isLOD )
			emit nif->lodSliderChanged(true);
	}
}

void BSShape::updateData( const NifModel * nif )
{
	CellSpeed::Acc speedAcc( "shape data read from the document" );   // lane SPEED1
	auto vertexFlags = nif->get<BSVertexDesc>(iBlock, "Vertex Desc");

	isDynamic = nif->blockInherits(iBlock, "BSDynamicTriShape");

	hasVertexColors = vertexFlags.HasFlag(VertexAttribute::VA_COLOR);

	dataBound = BoundSphere(nif, iBlock);

	// Is the shape skinned?
	resetSkinning();
	if ( vertexFlags.HasFlag(VertexAttribute::VA_SKINNING) ) {
		isSkinned = true;

		QString skinInstName, skinDataName;
		if ( nif->getBSVersion() >= 130 ) {
			skinInstName = "BSSkin::Instance";
			skinDataName = "BSSkin::BoneData";
		} else {
			skinInstName = "NiSkinInstance";
			skinDataName = "NiSkinData";
		}

		iSkin = nif->getBlockIndex( nif->getLink( nif->getIndex( iBlock, "Skin" ) ), skinInstName );
		if ( iSkin.isValid() ) {
			iSkinData = nif->getBlockIndex( nif->getLink( iSkin, "Data" ), skinDataName );
			if ( nif->getBSVersion() == 100 )
				iSkinPart = nif->getBlockIndex( nif->getLink( iSkin, "Skin Partition" ), "NiSkinPartition" );
		}
	}

	// Fill vertex data
	resetVertexData();
	indices32.clear();
	wwFarInst.reset();
	// lane SPEED1: a welded cell shape's arrays wait beside the document (src/cellmesh.h) in the values the
	// document would hand back; taken as they are (shared, not copied)
	if ( const QSharedPointer<CellMesh> cm = cellMeshFor( nif, iBlock ) ) {
		{
			CellMeshQuiet quiet;   // the empty array's index is wanted, not its rows
			iData = nif->getIndex( iBlock, "Vertex Data" );
		}
		verts = cm->verts;
		norms = cm->norms;
		colors = cm->colors;
		tangents = cm->tangents;
		bitangents = cm->bitangents;
		coords.append( cm->coords );
		resetSkeletonData();
		triangles = cm->triangles;
		indices32 = cm->indices32;
		wwFarInst = cm->inst;
		wwFarMask( nif );
		removeInvalidIndices();
		updateLodLevel();
		return;
	}
	int numVerts = 0;
	if ( isSkinned && iSkinPart.isValid() ) {
		// For skinned geometry, the vertex data is stored in the NiSkinPartition
		// The triangles are split up among the partitions
		iData = nif->getIndex( iSkinPart, "Vertex Data" );
		int dataSize = nif->get<int>( iSkinPart, "Data Size" );
		int vertexSize = nif->get<int>( iSkinPart, "Vertex Size" );
		if ( iData.isValid() && dataSize > 0 && vertexSize > 0 )
			numVerts = dataSize / vertexSize;
	} else {
		iData = nif->getIndex( iBlock, "Vertex Data" );
		if ( iData.isValid() )
			numVerts = nif->rowCount( iData );
	}

	TexCoords coordset; // For compatibility with coords list

	QVector<Vector4> dynVerts;
	if ( isDynamic ) {
		dynVerts = nif->getArray<Vector4>( iBlock, "Vertices" );
		int nDynVerts = dynVerts.size();
		if ( nDynVerts < numVerts )
			numVerts = nDynVerts;
	}

	static const char *	attrNames[8] = {
		"Vertex", "Bitangent X", "Bitangent Y", "Bitangent Z", "UV", "Normal", "Tangent", "Vertex Colors"
	};
	int	attrRows[8];
	for ( int i = 0; i < 8; i++ ) {
		QModelIndex	j = nif->getIndex( nif->getIndex( iData, 0 ), attrNames[i] );
		attrRows[i] = ( j.isValid() ? j.row() : -1 );
	}
	auto	vertsData = verts.fill( Vector3(), numVerts ).data();
	auto	normsData = norms.fill( Vector3(), numVerts ).data();
	auto	colorsData = colors.fill( Color4( 0.0f, 0.0f, 0.0f, 1.0f ), numVerts ).data();
	auto	tangentsData = tangents.fill( Vector3(), numVerts ).data();
	auto	bitangentsData = bitangents.fill( Vector3(), numVerts ).data();
	auto	coordsetData = coordset.fill( Vector2(), numVerts ).data();
	for ( int i = 0; i < numVerts; i++ ) {
		auto idx = nif->getIndex( iData, i );
		if ( !idx.isValid() )
			continue;
		auto item = nif->getItem( idx );
		if ( !item )
			continue;

		float bitX;

		if ( isDynamic ) {
			auto& dynv = dynVerts.at(i);
			vertsData[i] = Vector3( dynv );
			bitX = dynv[3];
		} else {
			vertsData[i] = nif->get<Vector3>( item->child( attrRows[0] ) );	// "Vertex"
			bitX = nif->get<float>( item->child( attrRows[1] ) );	// "Bitangent X"
		}

		// Bitangent Y/Z
		auto bitY = nif->get<float>( item->child( attrRows[2] ) );	// "Bitangent Y"
		auto bitZ = nif->get<float>( item->child( attrRows[3] ) );	// "Bitangent Z"

		coordsetData[i] = nif->get<HalfVector2>( item->child( attrRows[4] ) );	// "UV"
		normsData[i] = nif->get<ByteVector3>( item->child( attrRows[5] ) );	// "Normal"
		tangentsData[i] = nif->get<ByteVector3>( item->child( attrRows[6] ) );	// "Tangent"
		bitangentsData[i] = Vector3( bitX, bitY, bitZ );

		auto vcItem = item->child( attrRows[7] );	// "Vertex Colors"
		if ( vcItem )
			colorsData[i] = nif->get<ByteColor4>( vcItem );
	}

	// Add coords as the first set of QList
	coords.append( coordset );

	numVerts = int( verts.size() );

	// Fill triangle data
	resetSkeletonData();
	if ( isSkinned && iSkinPart.isValid() ) {
		auto iPartitions = nif->getIndex( iSkinPart, "Partitions" );
		if ( iPartitions.isValid() ) {
			int n = nif->rowCount( iPartitions );
			for ( int i = 0; i < n; i++ ) {
				auto iPart = nif->getIndex( iPartitions, i );
				partitions.append( SkinPartition( nif, iPart ) );
				triangles << partitions.constLast().triangles;
			}
		}
	} else {
		auto iTriData = nif->getIndex( iBlock, "Triangles" );
		if ( iTriData.isValid() )
			triangles = nif->getArray<Triangle>( iTriData );
	}
	wwFarMask( nif );
	removeInvalidIndices();
	updateLodLevel();

	// Fill skeleton data
	if ( isSkinned && iSkin.isValid() ) {
		bones = nif->getLinkArray( iSkin, "Bones" );
		auto nTotalBones = bones.size();

		boneData.fill( BoneData(), nTotalBones );
		for ( int i = 0; i < nTotalBones; i++ )
			boneData[i].bone = bones[i];

		boneWeights0.assign( size_t( numVerts ), FloatVector4( 0.0f ) );
		boneWeights1.clear();

		for ( int i = 0; i < numVerts; i++ ) {
			auto idx = nif->getIndex( iData, i );
			auto wts = nif->getArray<float>( idx, "Bone Weights" );
			auto bns = nif->getArray<quint8>( idx, "Bone Indices" );
			if ( wts.size() < 4 || bns.size() < 4 )
				continue;

			size_t	k = 0;
			for ( int j = 0; j < 4; j++ ) {
				if ( bns[j] < nTotalBones && wts[j] > 0.00001f ) {
					boneWeights0[i][k] = float( bns[j] ) + ( std::min( wts[j], 1.0f ) * float( 65535.0 / 65536.0 ) );
					k++;
				}
			}
		}

		auto b = nif->getIndex( iSkinData, "Bone List" );
		for ( int i = 0; i < nTotalBones; i++ )
			boneData[i].setTransform( nif, nif->getIndex( b, i ) );
	}
}

QModelIndex BSShape::vertexAt( int idx ) const
{
	auto nif = scene->nifModel;
	if ( !nif )
		return QModelIndex();

	// Vertices are on NiSkinPartition in version 100
	auto blk = iBlock;
	if ( iSkinPart.isValid() ) {
		if ( isDynamic )
			return nif->getIndex( nif->getIndex( blk, "Vertices" ), idx );

		blk = iSkinPart;
	}

	// Preserve attribute selection if another vertex of the same shape was already selected
	auto iVertex = nif->getIndex( nif->getIndex( blk, "Vertex Data" ), idx );
	if ( scene->currentIndex.isValid() && scene->currentIndex.parent().parent() == iVertex.parent() )
		return nif->getIndex( iVertex, scene->currentIndex.row() );
	// otherwise default to selecting vertex position
	return nif->getIndex( iVertex, "Vertex" );
}

QModelIndex BSShape::triangleAt( int idx ) const
{
	auto nif = scene->nifModel;
	if ( !nif )
		return QModelIndex();

	auto blk = iBlock;
	if ( iSkinPart.isValid() ) {
		// Triangles are on NiSkinPartition in version 100
		for ( int i = 0; i < partitions.size(); i++ ) {
			int n = int( partitions.at( i ).triangles.size() );
			if ( idx < n ) {
				auto iPart = nif->getIndex( nif->getIndex( iSkinPart, "Partitions" ), i );
				return nif->getIndex( nif->getIndex( iPart, "Triangles" ), idx );
			}
			idx -= n;
		}
		return QModelIndex();
	}

	return nif->getIndex( nif->getIndex( blk, "Triangles" ), idx );
}

void BSShape::transformShapes()
{
	if ( isHidden() )
		return;

	auto nif = scene->nifModel;
	if ( !nif ) {
		clear();
		return;
	}

	Node::transformShapes();

	if ( !( isSkinned && scene->hasOption(Scene::DoSkinning) ) ) [[likely]] {
		transformRigid = true;
		return;
	}

	updateBoneTransforms();
}

void BSShape::drawShapes( NodeList * secondPass )
{
	if ( isHidden() )
		return;
	if ( !wwFarInst )	// lane VKFLIGHT18: a far LOD ring flushes in its own draw (its RT / DG twins queue: cellfarinst.cpp)
		CellFarGround::vkFlushBefore( scene, id() );	// lane VKFAR4: the queued far-ground tiles before any other shape

	// TODO: Only run this if BSXFlags has "EditorMarkers present" flag
	if ( !scene->hasOption(Scene::ShowMarkers) && name.contains( QLatin1StringView("EditorMarker") ) )
		return;

	// lane MUSGI1: the game's fake fog / shaft cards while our Volumetric Air is on (gl/fakeair.h)
	if ( name.contains( QLatin1StringView( "FakeAir " ) ) && wwFakeAirHidden() )
		return;

	// lane PERFLOAD1 P8: the LOD preview's one ring alone (terrain, water and objects of the other rings left out)
	if ( name.startsWith( QLatin1StringView( "FarLOD " ) ) && LodPreview::ringHides( name ) )
		return;

	// flat shading: GLView fills the geometry with uniform grey instead
	if ( scene->flatGrey && !scene->selecting )
		return;

	// lane FARWATER1: far water waits for its dry mask's lookup (SHORE2 drew it whole over dry land for ~2 s)
	if ( wwCellWaterHeld( scene, id() ) )
		return;

	// Draw translucent meshes in second pass
	if ( secondPass && drawInSecondPass ) {
		secondPass->add( this );
		return;
	}
	// lane WATER1: a cell water surface draws after the opaque frame it refracts (src/features/water/cellwater.h)
	if ( secondPass && wwCellWaterWanted( scene, id() ) ) {
		secondPass->add( this );
		return;
	}
	// lane FARDRAW1: an instanced far ring has no vertex rows; its visible tiles draw in one indirect call
	if ( wwFarInst ) {
		if ( secondPass && GpuDriven::mainArmed() && GpuDriven::mainTake( this, GpuDriven::Rest ) )
			return;
		if ( scene->selecting || !scene->nifModel )
			return;
		/* lane FARLOOK1101 (gl/cellfarinst.h): with the far splat on, the opaque pass draws the rows at or over S and
		 * queues the shape again; the second pass (no list) draws the rows under S blended */
		int splat = 0;
		if ( CellFarInst::splatPx() > 0.0f ) {
			if ( secondPass ) {
				secondPass->add( this );
				wwFarSplatPending = true;
				splat = 1;
			} else if ( wwFarSplatPending ) {
				wwFarSplatPending = false;
				splat = 2;
			}
		}
		glEnable( GL_POLYGON_OFFSET_FILL );
		glPolygonOffset( 1.0f, 2.0f );
		if ( scene->nifModel->getBSVersion() >= 151 )
			glEnable( GL_FRAMEBUFFER_SRGB );
		else
			glDisable( GL_FRAMEBUFFER_SRGB );
		shader = scene->renderer->setupProgram( this, shader );
		if ( shader )
			CellFarInst::draw( scene->renderer, scene, *wwFarInst, shader, viewTrans(), splat );
		glDisable( GL_POLYGON_OFFSET_FILL );
		return;
	}
	/* lane GPUDRIVEN1: the walk queues the shape by render state (gl/cellqueue.h) and draws it at the flush. A shape
	 * whose result depends on what is under it (skinned, blended, decal, effect, x-ray, hidden triangles, no depth
	 * write) goes in the last queue, which keeps tree order. */
	if ( secondPass && GpuDriven::mainArmed() ) {
		int q = GpuDriven::Opaque;
		if ( isSkinned || surfaceDecal || effectDecal || bsesp || wwSceneXRay() || isGhosted() || !depthWrite || !depthTest
			|| ( alphaProperty && alphaProperty->hasAlphaBlend() ) || scene->hiddenTris.contains( nodeId ) )
			q = GpuDriven::Rest;
		else if ( wwAlphaTested() )
			q = GpuDriven::AlphaTest;
		else if ( isDoubleSided )
			q = GpuDriven::TwoSided;
		if ( q != GpuDriven::Rest )
			GpuDrivenB::note( this, { q, isDoubleSided, isVertexAlphaAnimation, lodTriangleCount == triangles.size(), shader } );
		if ( GpuDriven::mainTake( this, q ) )
			return;
	}

	auto nif = scene->nifModel;

	/* lane BINDLESSPERF1: a draw that may take the bindless pool finds its geometry without binding it; its own array is
	 * bound below only when the draw is not pooled (no vertex array query, one bind a draw) */
	const bool blDefer = !scene->selecting && scene->renderer && WwBl::fastOn();
	if ( blDefer )
		scene->renderer->wwVaoDefer = true;
	WwUp::st().meshMayDefer = !scene->selecting;	// lane EMPTY240 R4-1: a new mesh over the budget waits a paint
	const bool shapeBound = nif && bindShape();
	WwUp::st().meshMayDefer = false;
	if ( blDefer )
		scene->renderer->wwVaoDefer = false;
	if ( !shapeBound )
		return;
	// lane EMPTY240 R6-4: a shape's first program pick counts against the paint's upload budget; past it the shape waits
	const bool wwFirstPick = !shader && !scene->selecting;
	if ( wwFirstPick && WwUp::pickWaits() )
		return;
	const unsigned int blOwnVao = blDefer ? scene->renderer->wwShapeVao() : 0u;

	int	selectionFlags = scene->selecting;
	if ( ( selectionFlags & int(Scene::SelVertex) ) && drawInSecondPass ) [[unlikely]] {
		glDisable( GL_FRAMEBUFFER_SRGB );
		drawVerts();
		return;
	}

	if ( !selectionFlags && ( bsesp || ( bslsp && bslsp->hasRefraction ) ) && wwCellProbePass( scene )
		&& !( bsesp && wwCellFxLitProbeShape( scene, id() ) )	// lane FXLIT1: its own probes (70..74) draw the lit effects alone
		&& !( effectDecal && wwCellDecalLitProbe() ) )	// lane DECALLIT1: the gate's probe draws the effect decals' light
		return;	// lane EFX1: a harness probe pass measures the surfaces, not the effects or glass over them
	if ( !selectionFlags && drawInSecondPass && wwCellAlbedoProbePass( scene ) )
		return;	// lane GICAL1: probe 80 compares the surfaces with the bake's, which leaves blends and decals out
	/* lane DECALLIT1: WW_CELL_DECALLIT_HIDE=1 draws no decal (of the lighting shader or the effect shader), =2 no effect
	 * decal only (the surface's own decals stay, as the wall the effect decal lies on), so a harness reads the wall under
	 * them at the same pixels (tests/spells/decallit1_cell.sh); never set in a picture bungo looks at */
	WW_SWITCH_STATIC( int, decalHide, wwEnvInt( "WW_CELL_DECALLIT_HIDE" ) );
	if ( decalHide && !selectionFlags && ( effectDecal || ( decalHide == 1 && surfaceDecal ) ) )
		return;

	// Render polygon fill slightly behind alpha transparency and wireframe
	glEnable( GL_POLYGON_OFFSET_FILL );
	if ( drawInSecondPass )
		glPolygonOffset( 0.5f, 1.0f );
	else
		glPolygonOffset( 1.0f, 2.0f );

	auto	context = scene->renderer;

	qsizetype	numTriangles = std::clamp< qsizetype >( lodTriangleCount, 0, triangles.size() );
	const void * const mdiHint = shader;	// lane BINDLESSMDI1: a follower must pick the same program from the same hint

	if ( !selectionFlags ) [[likely]] {
		if ( nif->getBSVersion() >= 151 )
			glEnable( GL_FRAMEBUFFER_SRGB );
		else
			glDisable( GL_FRAMEBUFFER_SRGB );
		/* lane PERF2FIX1: an opaque-only pass skips a sorted shape that wrote nothing there last frame, leaving the
		 * masks and offset as its draw would (wwCellAoDraw / wwCellSsrDraw close both for it) */
		const bool cutSkip = !wwSceneXRay() && !isGhosted() && !wwCellDrawProbeOn() && wwOpaqueCutSkips( this );
		if ( cutSkip && !wwOpaqueCutChecking() ) {
			glColorMask( GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE );
			glDepthMask( GL_FALSE );
			glDisable( GL_POLYGON_OFFSET_FILL );
			return;
		}
		{
			PassTime::CpuScope ptSetup( PassTime::ShapeSetup );	// lane PERF1
			WwUp::Charge wwPickCharge( wwFirstPick, true );	// lane EMPTY240 R6-4
			shader = context->setupProgram( this, shader );
		}
		wwCellAnimObjNoteDraw( static_cast<const Node *>( this ) );	// lane FIREFX1 (a no-op unless the census listens)
		if ( wwOpaqueCutChecking() && wwOpaqueCutArmed() )
			wwOpaqueCutCheckNote( cutSkip, name );

	} else if ( auto prog = context->useProgram( "selection.prog" ); prog ) {
		if ( nif->getBSVersion() >= 151 )
			glDisable( GL_FRAMEBUFFER_SRGB );

		setUniforms( prog );
		prog->uni1i( "selectionFlags", selectionFlags & 5 );
		prog->uni1i( "selectionParam", ( !( selectionFlags & int(Scene::SelVertex) ) ? nodeId : -1 ) );
	}

	// Blender-style X-ray: constant-alpha blend over whatever is behind,
	// without writing depth, so everything shows through everything.
	// The Block List's per-block see-through disc is the same blend, asked for
	// one subtree instead of the whole scene (Scene::ghostNodes).
	bool xRayDraw = ( ( wwSceneXRay() || isGhosted() ) && !scene->selecting );	// Wave 317o: never the far field
	if ( xRayDraw ) {
		glEnable( GL_BLEND );
		context->fn->glBlendColor( 1.0f, 1.0f, 1.0f, 0.45f );
		glBlendFunc( GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA );
		WwCellUni::noteBlend( true );	// lane CELLUNI6: through the draw's blend note
		WwCellUni::noteBlendDst( GL_ONE_MINUS_CONSTANT_ALPHA );
		glDepthMask( GL_FALSE );
	}
	/* lane IMPOSTORSSS2: channel 14, the impostor bake's stacked transmission. Every layer multiplies into a
	 * white target: depth test and depth write off, dst = dst x src. A shape the stack program did not take
	 * (an effect shader) draws nothing, so it
	 * multiplies nothing (t = 1: light passes it, the opposite of the opaque rule; every lighting shape takes it). Planted (gates only) 2: depth on, blend replace = the front layer. */
	const bool sssStackDraw = wwLodChannelView == 14 && !selectionFlags;
	GLint sssPrevBlend[4] = { GL_ONE, GL_ZERO, GL_ONE, GL_ZERO };
	if ( sssStackDraw ) {
		if ( !shader || shader->name != std::string_view( "fo4_sss.prog" ) ) {
			glDisable( GL_POLYGON_OFFSET_FILL );	// as the early-outs above leave
			return;
		}
		glGetIntegerv( GL_BLEND_SRC_RGB, &sssPrevBlend[0] );
		glGetIntegerv( GL_BLEND_DST_RGB, &sssPrevBlend[1] );
		glGetIntegerv( GL_BLEND_SRC_ALPHA, &sssPrevBlend[2] );
		glGetIntegerv( GL_BLEND_DST_ALPHA, &sssPrevBlend[3] );
		if ( wwSssStackPlant == 2 ) {
			glEnable( GL_DEPTH_TEST );
			glDepthMask( GL_TRUE );
			glDisable( GL_BLEND );
			WwCellUni::noteBlend( false );
		} else {
			glDisable( GL_DEPTH_TEST );
			glDepthMask( GL_FALSE );
			glEnable( GL_BLEND );
			context->fn->glBlendFuncSeparate( GL_ZERO, GL_SRC_COLOR, GL_ZERO, GL_ONE );
			WwCellUni::noteBlend( true );
			WwCellUni::noteBlendDst( GL_SRC_COLOR );
		}
	}
	// lane CELLUNI6: GL_BLEND below from this draw's blend note (a pick has none); WW_CELL_UNI6_RED=bsshape: asked
	const bool blendHeld = !selectionFlags && !wwCellUni6Red( "bsshape" );
	auto blendNow = [blendHeld]() {
		return WwCellUni::blendFor( blendHeld, wwSetupMemoChecking(), []() { return glIsEnabled( GL_BLEND ) != GL_FALSE; } );
	};

	// edit-mode hidden triangles (Blender H): draw only the visible index
	// runs; the cached element buffer is reused with byte offsets
	const QSet<int> * hiddenT = nullptr;
	{
		auto ith = scene->hiddenTris.constFind( nodeId );
		if ( ith != scene->hiddenTris.constEnd() && !ith->isEmpty() )
			hiddenT = &( *ith );
	}

	/* finalfix (SUNCELL1): a blended draw into the multisampled RGBA8 window frame draws single-sample. Blending
	 * with MSAA there came out +-1 step differently run to run on identical inputs (Vault111Cryo: 1-3 px); with the
	 * blended draws single-sample two runs match. The fp32 linear frame (gl/cellhdr.cpp) blends deterministically
	 * and keeps MSAA. The game itself draws blended geometry without MSAA. */
	/* lane VOLPART1: a volumetric lit effect card (gl/cellvolair.h) draws with no depth test while its soft slab is on
	 * (the slab's fade is the occlusion: no hard line where it meets the ground or a wall); gates only, the plate hides
	 * it and the dump draws its probe */
	int vpFx = 0;
	if ( !selectionFlags ) {
		const auto * cur = context->getCurrentProgram();
		if ( cur && cur->name == std::string_view( "fo4_effectcell.prog" ) )
			vpFx = wwVolPartFx();
	}
	if ( ( vpFx & 1 ) && wwVolPartHidden() )
		numTriangles = 0;
	GLint vpPrevDepth = GL_LEQUAL;
	if ( vpFx & 2 ) {
		glGetIntegerv( GL_DEPTH_FUNC, &vpPrevDepth );
		glDepthFunc( GL_ALWAYS );
	}

	// lane FARPAGES1: ring 0's ground draws, every Far ground option (the judge compares the total)
	const bool fgZone = !selectionFlags && CellFarGround::ring0( nif, id() );
	if ( fgZone )
		PassTime::subBegin( PassTime::FarGroundDraw );
	const bool singleSample = !wwCellHdrActive() && blendNow() && glIsEnabled( GL_MULTISAMPLE );	// lane PERF1: the cheap test first
	if ( singleSample )
		glDisable( GL_MULTISAMPLE );

	// lane BINDLESS2: a bindless draw reads its geometry from its vertex layout's arena (one vertex array a layout)
	if ( blDefer ) {	// lane BINDLESSPERF1
		bool pooled = false;
		const auto * cp = context->getCurrentProgram();
		if ( !hiddenT && numTriangles > 0 && cp && cp->wwBindless ) {
			PassTime::DrawCpuScope blT( PassTime::CpuBlGeo );
			pooled = WwBl::poolBind( this, context->fn, blOwnVao );
		}
		if ( !pooled )
			context->fn->glBindVertexArray( blOwnVao );
	} else if ( !selectionFlags && !hiddenT && numTriangles > 0 ) {
		const auto * cp = context->getCurrentProgram();
		if ( cp && cp->wwBindless ) {
			GLint ownVao = 0;
			glGetIntegerv( GL_VERTEX_ARRAY_BINDING, &ownVao );
			WwBl::poolBind( this, context->fn, GLuint( ownVao ) );
		}
	}
	// lane SUNCELL1: a welded cell shape draws only the placements that touch the camera's frustum (gl/cellcull.h)
	if ( !selectionFlags && numTriangles > 0 )
		wwEndlessSeaDrawBegin( scene, id(), (long long) numTriangles );	// MODULES1 10b-6: a no-op but for the sea sheet
	static std::vector<std::uint32_t> cullRanges;
	if ( !selectionFlags )
		GpuDrivenB::learn( this, shader );	// step B: the state this draw runs with
	static std::vector<std::uint32_t> fadeKeep, fadeBand;	// lane DECALS1
	static std::vector<float> fadeAlpha;
	if ( numTriangles > 0 && !hiddenT && !selectionFlags && wwCellWaterVkDraw( int( numTriangles * 3 ) ) ) {
		// lane VKWATER3: the water drew on the present device (cellwater.h)
	} else if ( fgZone && numTriangles > 0 && !hiddenT && CellFarGround::vkDraw( scene, context->getCurrentProgram(), id(),
		int( numTriangles * 3 ), WwBl::geo.on ? (long long) WwBl::geo.idxOff : 0, WwBl::geo.on ? int( WwBl::geo.baseVertex ) : 0 ) ) {
		// lane VKFAR3: ring 0's ground drew on the present device (cellfarground.h)
	} else if ( numTriangles > 0 && !hiddenT && !selectionFlags && wwLookOn( WwLook::DecalFade )
		&& !wwCellProbePass( scene ) && !wwCellAlbedoProbePass( scene )
		&& wwCellDecalFadeRanges( scene, this, id(), std::int64_t( numTriangles ), fadeKeep, fadeBand, fadeAlpha ) ) {
		// lane DECALS1: a decal-flag shape's near placements whole, the fading band one draw each with its alpha
		static std::vector<GLsizei> fadeCounts;
		static std::vector<const void *> fadeOffsets;
		fadeCounts.clear();
		fadeOffsets.clear();
		for ( size_t k = 0; k + 1 < fadeKeep.size(); k += 2 ) {
			fadeCounts.push_back( GLsizei( fadeKeep[k + 1] * 3 ) );
			fadeOffsets.push_back( (const void *) ( size_t( fadeKeep[k] ) * 6 ) );
		}
		// lane VKOBJ9: the kept placements on a twin as the cull site tries them (vkCellDraw, then the bl twins)
		if ( !fadeCounts.empty()
			&& !WwBl::vkCellDraw( context->getCurrentProgram(), fadeCounts.data(), fadeOffsets.data(), GLsizei( fadeCounts.size() ),
				size_t( verts.size() ) )
			&& !WwBl::vkBlDraw( context->getCurrentProgram(), fadeCounts.data(), fadeOffsets.data(), GLsizei( fadeCounts.size() ),
				size_t( verts.size() ), true ) ) {
			WwBl::multiDrawElements( context->fn, fadeCounts.data(), fadeOffsets.data(), GLsizei( fadeCounts.size() ),
				GLenum( context->triMode() ) );
			PassTime::countDraw( qint64( fadeCounts.size() ) );
		}
		if ( !fadeAlpha.empty() ) {
			auto * cur = context->getCurrentProgram();
			const int la = cur ? cur->uniLocation( "alpha" ) : -1;
			const int lf = cur ? cur->uniLocation( "alphaFlags" ) : -1;
			GLint aFlags = 0;
			GLfloat a0 = 1.0f;
			if ( lf >= 0 )
				context->fn->glGetUniformiv( cur->id, lf, &aFlags );
			if ( la >= 0 )
				context->fn->glGetUniformfv( cur->id, la, &a0 );
			// a blended shape scales its own alpha; any other blends by a constant alpha for the band
			const bool viaAlpha = la >= 0 && ( aFlags & 8 ) != 0 && blendNow();
			GLint prevBlend[4] = { GL_ONE, GL_ZERO, GL_ONE, GL_ZERO };
			GLfloat prevColor[4] = { 0, 0, 0, 0 };
			const bool blendWas = blendNow();
			if ( !viaAlpha ) {
				glGetIntegerv( GL_BLEND_SRC_RGB, &prevBlend[0] );
				glGetIntegerv( GL_BLEND_DST_RGB, &prevBlend[1] );
				glGetIntegerv( GL_BLEND_SRC_ALPHA, &prevBlend[2] );
				glGetIntegerv( GL_BLEND_DST_ALPHA, &prevBlend[3] );
				glGetFloatv( GL_BLEND_COLOR, prevColor );
				glEnable( GL_BLEND );
				glBlendFunc( GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA );
			}
			qint64 bandGl = 0;
			for ( size_t k = 0; k < fadeAlpha.size(); k++ ) {
				if ( viaAlpha )
					cur->uni1f_l( la, a0 * fadeAlpha[k] );
				else
					context->fn->glBlendColor( 0.0f, 0.0f, 0.0f, fadeAlpha[k] );
				/* lane VKOBJ9: a band draw on a non-bindless twin (vkCellDraw reads GL's loose alpha as set above); the constant-alpha
				 * band is refused there by name (objBlFrameRead: no blend constants). Lane VKOBJ19: then the bl twins (the bl row holds
				 * no alpha: objBlLoose reads GL's loose alpha per call, so the band's a0 x fade reaches them) */
				const GLsizei bandCount = GLsizei( fadeBand[2 * k + 1] * 3 );
				const void * bandOff = (const void *) ( size_t( fadeBand[2 * k] ) * 6 );
				if ( WwBl::vkCellDraw( cur, &bandCount, &bandOff, 1, size_t( verts.size() ) )
					|| WwBl::vkBlDraw( cur, &bandCount, &bandOff, 1, size_t( verts.size() ), true ) )
					continue;
				WwBl::drawElements( context->fn, bandCount, size_t( fadeBand[2 * k] ) * 6, GLenum( context->triMode() ) );
				bandGl++;
			}
			PassTime::countDraw( bandGl );
			if ( viaAlpha ) {
				cur->uni1f_l( la, a0 );
			} else {
				context->fn->glBlendFuncSeparate( GLenum( prevBlend[0] ), GLenum( prevBlend[1] ), GLenum( prevBlend[2] ),
					GLenum( prevBlend[3] ) );
				context->fn->glBlendColor( prevColor[0], prevColor[1], prevColor[2], prevColor[3] );
				if ( !blendWas )
					glDisable( GL_BLEND );
			}
		}
	} else if ( numTriangles > 0 && !hiddenT && !selectionFlags && GpuDrivenB::draw( scene, this, numTriangles ) ) {
		// step B drew it: its clusters from the GPU cull's commands (gl/cellgpucull.h)
	} else if ( numTriangles > 0 && !hiddenT && !selectionFlags && !wwCellProbePass( scene ) && !wwCellAlbedoProbePass( scene )
		&& wwCellCullCamera( scene, this, id(), std::int64_t( numTriangles ), cullRanges ) ) {
		// finalfix: the kept ranges go down as ONE multi-draw, so culling never costs more calls than drawing it all
		static std::vector<GLsizei> cullCounts;
		static std::vector<const void *> cullOffsets;
		cullCounts.clear();
		cullOffsets.clear();
		for ( size_t k = 0; k + 1 < cullRanges.size(); k += 2 ) {
			cullCounts.push_back( GLsizei( cullRanges[k + 1] * 3 ) );
			cullOffsets.push_back( (const void *) ( size_t( cullRanges[k] ) * 6 ) );
		}
		// lane VKWATER3 G4: a fo4_cell / fo4_cellcsm shape on Vulkan (WW_VKOBJ_SHADE, the base variant; `vk objcell:`)
		if ( !cullCounts.empty() && !wwMdiDraw( mdiHint, &cullRanges, numTriangles )
			&& !WwBl::vkCellDraw( context->getCurrentProgram(), cullCounts.data(), cullOffsets.data(), GLsizei( cullCounts.size() ),
				size_t( verts.size() ) )
			&& !WwBl::vkBlDraw( context->getCurrentProgram(), cullCounts.data(), cullOffsets.data(), GLsizei( cullCounts.size() ),
				size_t( verts.size() ) ) ) {
			// lane VKOBJ5: a fo4_cellbl shape outside a run on Vulkan (`vk objskin:` / `vk objalpha:` / `vk objrigid:`; unpooled `vk objown:`)
			WwBl::multiDrawElements( context->fn, cullCounts.data(), cullOffsets.data(), GLsizei( cullCounts.size() ),
				GLenum( context->triMode() ) );
			PassTime::countDraw( qint64( cullCounts.size() ) );	// lane PERF1
		}
	} else if ( numTriangles > 0 && !hiddenT ) {
		// lane WATERLOOK1 step 2: GL_PATCHES under a program with a tessellation stage (the displaced water)
		const GLsizei vkCount = GLsizei( numTriangles * 3 );	// lane VKWATER3 G4: the shape's one command
		const void * vkOff = nullptr;
		if ( !wwMdiDraw( mdiHint, nullptr, numTriangles )
			&& ( selectionFlags || ( !WwBl::vkCellDraw( context->getCurrentProgram(), &vkCount, &vkOff, 1, size_t( verts.size() ) )
				&& !WwBl::vkBlDraw( context->getCurrentProgram(), &vkCount, &vkOff, 1, size_t( verts.size() ) ) ) ) ) {	// lane VKOBJ5: + the bl twins
			WwBl::drawElements( context->fn, GLsizei( numTriangles * 3 ), 0, GLenum( context->triMode() ) );
			PassTime::countDraw( 1 );	// lane PERF1
		}
	} else if ( numTriangles > 0 ) {
		qsizetype runStart = 0;
		for ( qsizetype i = 0; i <= numTriangles; i++ ) {
			bool hid = ( i < numTriangles ) && hiddenT->contains( int( i ) );
			if ( hid || i == numTriangles ) {
				if ( i > runStart )
					WwBl::countGl( 1 ), context->fn->glDrawElements( GLenum( context->triMode() ), GLsizei( ( i - runStart ) * 3 ),
						GL_UNSIGNED_SHORT, (void *) ( size_t( runStart ) * 6 ) );
				runStart = i + 1;
			}
		}
	}
	wwEndlessSeaDrawEnd();
	WwBl::poolEnd( context->fn );	// lane BINDLESS2: the shape's own vertex array again
	if ( singleSample )
		glEnable( GL_MULTISAMPLE );
	if ( fgZone )
		PassTime::subEnd( PassTime::FarGroundDraw );
	if ( vpFx & 2 )
		glDepthFunc( GLenum( vpPrevDepth ) );
	if ( ( vpFx & 1 ) && numTriangles > 0 && !hiddenT ) {
		const GLsizei n = GLsizei( numTriangles * 3 );
		wwVolPartFxDump( scene, [context, n]() {
			context->fn->glDrawElements( GL_TRIANGLES, n, GL_UNSIGNED_SHORT, (void *) 0 );
		}, id(), getName() );
	}
	if ( !selectionFlags && wwCellDrawProbeOn() )	// lane PERF1: the label is built only for the probe
		wwCellDrawProbe( scene, QStringLiteral( "shape %1 '%2' second=%3" ).arg( id() ).arg( name ).arg( int( drawInSecondPass ) ) );	// lane VOLAIR1 (gates only)

	if ( xRayDraw )
		glDepthMask( GL_TRUE );
	if ( sssStackDraw && wwSssStackPlant != 4 ) {	// lane IMPOSTORSSS2 (4: planted, left on): the next draw sets its own; nothing after this frame inherits ours
		glEnable( GL_DEPTH_TEST );
		glDepthMask( GL_TRUE );
		glDisable( GL_BLEND );
		context->fn->glBlendFuncSeparate( GLenum( sssPrevBlend[0] ), GLenum( sssPrevBlend[1] ), GLenum( sssPrevBlend[2] ),
			GLenum( sssPrevBlend[3] ) );
		WwCellUni::noteBlend( false );
	}

	glDisable( GL_POLYGON_OFFSET_FILL );

	if ( selectionFlags & int( Scene::SelVertex ) ) [[unlikely]]
		drawVerts();
}

bool BSShape::wwMdiDraw( const void * hint, const std::vector<std::uint32_t> * ranges, qsizetype numTris )
{
	if ( !WwBl::mdiOn() || !WwBl::geo.on || !hint || WwDp::mode() != 1 || !GpuDriven::mainPeekNext() )
		return false;
	auto * context = scene->renderer;
	auto * prog = context->getCurrentProgram();
	WW_SWITCH_STATIC( bool, census, !wwEnv( "WW_PROGRAM_CENSUS" ).trimmed().isEmpty() );
	if ( !prog || !prog->wwBindless || prog != shader || census || scene->xRay || wwCellFxResDrawing() || wwPbrmCensusArmed()
		|| wwOpaqueCutChecking() || wwCellDrawProbeOn() )
		return false;
	const WwDp::Packet * lp = WwDp::peek( this );
	if ( !lp || !WwDp::valid( *lp, prog ) )
		return false;
	const void * nif = scene->nifModel;
	float pomA = 0.0f, pomB = 0.0f;
	if ( wwCellWaterIsShape( nif, id() ) || wwCellGrassIs( scene, id() ) || wwCellDecalPomFor( nif, id(), pomA, pomB ) )
		return false;
	// what setupProgram notes before it picks the program: the VRS rate, the SSR flag, the palette flag
	const auto head = []( const BSShape * s ) -> int {
		const Material * m = s->bslsp ? s->bslsp->getMaterial() : nullptr;
		const bool vrs = ( s->alphaProperty && s->alphaProperty->hasAlphaTest() ) || ( m && m->hasAlphaTest() ) || s->bsesp
			|| ( s->bslsp && s->bslsp->pbrmValid );
		const bool ssr = m && m->isShaderMaterial() && m->hasEnvironmentMapping() && ( m->commonShaderFlags1() & 0x0040U );
		return int( vrs ) | ( int( ssr ) << 1 ) | ( int( s->bslsp && s->bslsp->greyscaleColor ) << 2 );
	};
	const int leadHead = head( this );
	const int leadVcAo = CellFarInst::vcAoType( name );	// MODULES1 10b-2: a run shares one farVcAo
	const bool leadLand = wwCellLandIs( nif, id() ), leadTerr = wwCellIsTerrainShape( this );
	const bool cullPass = !wwCellProbePass( scene ) && !wwCellAlbedoProbePass( scene );
	const bool fadeLook = cullPass && wwLookOn( WwLook::DecalFade );
	const std::uint32_t nLead = ranges ? std::uint32_t( ranges->size() / 2 ) : 1u;
	if ( !nLead || !WwBl::runOpen( context->fn, nLead ) )
		return false;
	const std::uintptr_t lOff = WwBl::geo.idxOff;
	const std::int32_t lBv = WwBl::geo.baseVertex;
	if ( ranges ) {
		for ( size_t k = 0; k + 1 < ranges->size(); k += 2 )
			WwBl::runCmd( GLsizei( ( *ranges )[k + 1] * 3 ), std::uintptr_t( ( *ranges )[k] ) * 6, lOff, lBv, 0 );
	} else {
		WwBl::runCmd( GLsizei( numTris * 3 ), 0, lOff, lBv, 0 );
	}
	static std::vector<BSShape *> joined;
	static std::vector<std::uint32_t> fr;
	joined.clear();
	for ( ;; ) {
		BSShape * f = dynamic_cast<BSShape *>( GpuDriven::mainPeekNext() );
		if ( !f || f == this || f->scene != scene || f->isHidden() || f->drawInSecondPass || f->wwFarInst || f->isSkinned
			|| f->surfaceDecal || f->effectDecal || f->bsesp || !f->bslsp || f->bslsp->hasRefraction || f->bslsp->pbrmValid
			|| f->isGhosted() || !f->depthWrite || !f->depthTest || ( f->alphaProperty && f->alphaProperty->hasAlphaBlend() )
			|| f->isDoubleSided != isDoubleSided || f->wwAlphaTested() != wwAlphaTested() || f->shader != hint
			|| f->isVertexAlphaAnimation != isVertexAlphaAnimation || ( !f->transformRigid && !f->boneTransforms.empty() )
			|| scene->hiddenTris.contains( f->nodeId ) || head( f ) != leadHead )
			break;
		if ( !scene->hasOption( Scene::ShowMarkers ) && f->name.contains( QLatin1StringView( "EditorMarker" ) ) )
			break;
		if ( CellFarInst::vcAoType( f->name ) != leadVcAo )
			break;
		const int fid = f->id();
		if ( wwCellWaterWanted( scene, fid ) || wwCellWaterIsShape( nif, fid ) || CellFarGround::twinFor( nif, fid ) != 0
			|| CellFarGround::ring0( nif, fid ) || wwCellGrassIs( scene, fid ) || wwCellLandIs( nif, fid ) != leadLand
			|| wwCellIsTerrainShape( f ) != leadTerr || wwOpaqueCutSkips( f ) || wwCellDecalPomFor( nif, fid, pomA, pomB )
			|| ( fadeLook && wwCellDecalFadeHas( scene, fid ) ) || GpuDrivenB::takes( f ) )
			break;
		const WwDp::Packet * fp = WwDp::peek( f );
		if ( !fp || !WwDp::valid( *fp, prog ) || !WwDp::sameButHandles( *lp, *fp ) )
			break;
		const qsizetype fTris = std::clamp< qsizetype >( f->lodTriangleCount, 0, f->triangles.size() );
		const auto * runs = cullPass ? wwCellCullRuns( nif, fid ) : nullptr;
		std::uintptr_t fOff = 0;
		std::int32_t fBv = 0;
		if ( fTris <= 0 || !WwBl::runRoom( runs ? std::uint32_t( runs->size() ) : 1u ) || !WwBl::runPoolPeek( f, fOff, fBv ) )
			break;
		// joined: its row as its own setup would stage it (the replay's handles, setUniforms' matrices)
		for ( const WwDp::Op & o : fp->ops ) {
			if ( o.kind != WwDp::BlTex )
				continue;
			std::uint64_t h = 0;
			std::memcpy( &h, fp->data.data() + o.off, 8 );
			WwBl::setSlot( o.a, h );
		}
		const Transform & v = f->viewTrans();
		WwBl::setMatrices( v.rotation.data(), v.toMatrix4().data() );
		const std::uint32_t rel = WwBl::runRow();
		GpuDrivenB::learn( f, prog );
		if ( cullPass && wwCellCullCamera( scene, f, fid, std::int64_t( fTris ), fr ) ) {
			for ( size_t k = 0; k + 1 < fr.size(); k += 2 )
				WwBl::runCmd( GLsizei( fr[k + 1] * 3 ), std::uintptr_t( fr[k] ) * 6, fOff, fBv, rel );
		} else {
			WwBl::runCmd( GLsizei( fTris * 3 ), 0, fOff, fBv, rel );
		}
		f->shader = prog;
		f->wwCutWrote = wwCutWrote;
		f->wwCutStamp = wwCutStamp;
		WwDp::counted( true, -1 );
		GpuDriven::mainSkipNext();
		joined.push_back( f );
		wwCellAnimObjNoteDraw( static_cast<const Node *>( f ) );	// lane FIREFX1: a follower draws in its leader's multi-draw
	}
	if ( !WwBl::runIssue( context->fn, prog ) )
		return false;
	PassTime::countDraw( 1 );
	// the geometry cache's use stamps, as each follower's own bind would leave them (no vertex array bind)
	context->wwVaoDefer = true;
	for ( BSShape * f : joined )
		f->bindShape();
	context->wwVaoDefer = false;
	return true;
}

void BSShape::drawVerts() const
{
	int	vertexSelected = -1;

	if ( !scene->selecting ) {
		bool	selected = ( iBlock == scene->currentBlock );
		if ( iSkinPart.isValid() ) {
			// Vertices are on NiSkinPartition in version 100
			selected |= ( iSkinPart == scene->currentBlock );
			selected |= isDynamic;
		}
		if ( selected && scene->nifModel ) {
			// Highlight selected vertex
			auto idx = scene->currentIndex;
			auto p = idx.parent();
			if ( auto i = scene->nifModel->getItem( p, false );
					i && ( i->hasStrType( "BSVertexData" ) || i->hasStrType( "BSVertexDataSSE" ) ) ) {
				vertexSelected = p.row();
			} else {
				auto n = idx.data( NifSkopeDisplayRole ).toString();
				if ( ( n == "Vertex Data" || n == "Vertices" ) && !scene->nifModel->isArray( idx ) )
					vertexSelected = idx.row();
			}
		}
	}

	Shape::drawVerts( GLView::Settings::vertexSelectPointSize, vertexSelected );
}

void BSShape::drawSelection() const
{
	if ( !scene->isSelModeVertex() ) {
		if ( scene->hasOption(Scene::ShowNodes) )
			Node::drawSelection();

		if ( !scene->isSelModeObject() )
			return;
	}

	auto nif = scene->nifModel;
	if ( isHidden() || !nif )
		return;
	auto idx = scene->currentIndex;
	auto blk = scene->currentBlock;

	bool extraData = false;
	if ( !scene->isSelModeVertex() ) {
		if ( !blk.isValid() )
			return;
		// Is the current block extra data
		if ( auto i = nif->getItem( blk ); i != nullptr )
			extraData = i->name().startsWith( QLatin1StringView("BSPackedCombined") );
		// Don't do anything if this block is not the current block
		//	or if there is not extra data
		if ( blk != iBlock && blk != iSkin && blk != iSkinData && blk != iSkinPart && !extraData )
			return;
	}

	auto	context = scene->renderer;
	if ( !( context && bindShape() ) )
		return;

	glDepthFunc( GL_LEQUAL );
	glEnable( GL_DEPTH_TEST );
	glDepthMask( GL_FALSE );
	glDisable( GL_CULL_FACE );
	glDisable( GL_FRAMEBUFFER_SRGB );

	if ( scene->isSelModeVertex() ) {
		drawVerts();
		return;
	}

	glEnable( GL_BLEND );
	context->fn->glBlendFuncSeparate( GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA );

	// Name of this index
	auto n = idx.data( NifSkopeDisplayRole ).toString();
	// Name of this index's parent
	auto p = idx.parent().data( NifSkopeDisplayRole ).toString();
	// Parent index
	auto pBlock = nif->getBlockIndex( nif->getParent( blk ) );

	glEnable( GL_POLYGON_OFFSET_FILL );
	glEnable( GL_POLYGON_OFFSET_LINE );
	glEnable( GL_POLYGON_OFFSET_POINT );
	glPolygonOffset( -1.0f, -2.0f );

	if ( !extraData ) {
		if ( n == "Bounding Sphere" ) {
			auto sph = BoundSphere( nif, idx );
			if ( sph.radius > 0.0f )
				Shape::drawBoundingSphere( sph, FloatVector4( 1.0f, 1.0f, 1.0f, 0.33f ) );
		} else if ( nif->getBSVersion() >= 151 && n == "Bounding Box" ) {
			const NifItem *	boundsItem = nif->getItem( idx );
			Vector3	boundsCenter, boundsDims;
			if ( boundsItem ) {
				boundsCenter = nif->get<Vector3>( boundsItem->child( 0 ) );
				boundsDims = nif->get<Vector3>( boundsItem->child( 1 ) );
			}
			float	minVal = std::min( boundsDims[0], std::min( boundsDims[1], boundsDims[2] ) );
			float	maxVal = std::max( boundsDims[0], std::max( boundsDims[1], boundsDims[2] ) );
			if ( minVal > 0.0f && maxVal < 2.1e9f )
				Shape::drawBoundingBox( boundsCenter, boundsDims, FloatVector4( 1.0f, 1.0f, 1.0f, 0.33f ) );
		}

	} else if ( pBlock == iBlock ) {
		QVector<QModelIndex> idxs;
		if ( n == "Bounding Sphere" ) {
			idxs += idx;
		} else if ( n.startsWith( QLatin1StringView("BSPackedCombined") ) ) {
			auto data = nif->getIndex( idx, "Object Data" );
			int dataCt = nif->rowCount( data );

			for ( int i = 0; i < dataCt; i++ ) {
				auto d = nif->getIndex( data, i );

				auto c = nif->getIndex( d, "Combined" );
				int cCt = nif->rowCount( c );

				for ( int j = 0; j < cCt; j++ ) {
					idxs += nif->getIndex( nif->getIndex( c, j ), "Bounding Sphere" );
				}
			}
		}

#if 0
		Vector3 pTrans = nif->get<Vector3>( nif->getIndex( pBlock, 1 ), "Translation" );
#endif
		BoundSphere sph( nif, pBlock );
		if ( sph.radius > 0.0f )
			Shape::drawBoundingSphere( sph, FloatVector4( 0.0f, 1.0f, 0.0f, 0.33f ) );

		for ( auto i : idxs ) {
			// Transform compound
			auto iTrans = nif->getIndex( i.parent(), 1 );
			Matrix mat = nif->get<Matrix>( iTrans, "Rotation" );
			//auto trans = nif->get<Vector3>( iTrans, "Translation" );
			float scale = nif->get<float>( iTrans, "Scale" );

			Vector3 bvC = nif->get<Vector3>( i, "Center" );
			float bvR = nif->get<float>( i, "Radius" );

			Transform t;
			t.rotation = mat.inverted();
			t.translation = bvC;
			t.scale = scale;

			scene->loadModelViewMatrix( scene->view.toMatrix4() * t );

			if ( bvR > 0.0 ) {
				scene->setGLColor( 1.0f, 1.0f, 1.0f, 0.33f );
				scene->drawSphereSimple( Vector3( 0, 0, 0 ), bvR, 72 );
			}
		}
	}

	bindShape();

	if ( n == "Vertex Data" || n == "Vertex" || n == "Vertices" ) {
		int	s = -1;
		if ( (n == "Vertex Data" && p == "Vertex Data")
			 || (n == "Vertices" && p == "Vertices") ) {
			s = idx.row();
		} else if ( n == "Vertex" ) {
			s = idx.parent().row();
		}

		Shape::drawVerts( GLView::Settings::vertexPointSize, s );
	}

	// Draw Normals, Tangents or Bitangents
	int	btnMask = 0;
	if ( n.contains( QLatin1StringView("Normal") ) )
		btnMask = 0x04;
	else if ( n.contains( QLatin1StringView("Tangent") ) )
		btnMask = 0x02;
	else if ( n.contains( QLatin1StringView("Bitangent") ) )
		btnMask = 0x01;
	if ( btnMask ) {
		int	s = scene->currentIndex.parent().row();
		Shape::drawVerts( GLView::Settings::tbnPointSize, s );
		float	normalScale = std::max< float >( bounds().radius / ( btnMask == 0x04 ? 8.0f : 16.0f ), 0.25f );
		Shape::drawNormals( btnMask, s, normalScale * viewTrans().scale );
	}

	// Draw Triangles
	if ( n == "Triangles" ) {
		int s = -1;
		if ( n == p ) {
			s = idx.row();
			if ( iSkinPart.isValid() ) {
				int i = idx.parent().parent().row();
				while ( i-- > 0 ) {
					if ( i < partitions.size() )
						s += int( partitions.at( i ).triangles.size() );
				}
			}
		}
		Shape::drawWireframe( scene->wireframeColor );
		if ( s >= 0 && s < triangles.size() )
			Shape::drawTriangles( s, 1, scene->highlightColor );
	}

	// Draw Segments/Subsegments
	if ( n == "Segment" || n == "Sub Segment" || n == "Num Primitives" ) {
		auto sidx = idx;
		int s;

		static const FloatVector4	cols[7] = {
			{ 1.0f, 0.0f, 0.0f, 0.5f }, { 0.0f, 1.0f, 0.0f, 0.5f }, { 0.0f, 0.0f, 1.0f, 0.5f },
			{ 1.0f, 1.0f, 0.0f, 0.5f }, { 0.0f, 1.0f, 1.0f, 0.5f }, { 1.0f, 0.0f, 1.0f, 0.5f },
			{ 1.0f, 1.0f, 1.0f, 0.5f }
		};

		glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
		setUniforms( scene->setupProgram( "selection.prog", GL_TRIANGLES ) );
		scene->loadModelViewMatrix( viewTrans() );

		auto type = idx.sibling( idx.row(), 1 ).data( NifSkopeDisplayRole ).toString();

		bool isSegmentArray = (n == "Segment" && type == "BSGeometrySegmentData" && nif->isArray( idx ));
		bool isSegmentItem = (n == "Segment" && type == "BSGeometrySegmentData" && !nif->isArray( idx ));
		bool isSubSegArray = (n == "Sub Segment" && nif->isArray( idx ));

		qsizetype off = 0;
		qsizetype cnt = 0;
		int numRec = 0;

		int o = 0;
		if ( isSegmentItem || isSegmentArray ) {
			o = 1; // Offset 1 row for < 130 BSGeometrySegmentData
		} else if ( isSubSegArray ) {
			o = -3; // Look 3 rows above for Sub Seg Array info
		}

		qsizetype maxTris = triangles.size();

		int loopNum = 1;
		if ( isSegmentArray )
			loopNum = nif->rowCount( idx );

		for ( int l = 0; l < loopNum; l++ ) {

			if ( n != "Num Primitives" && !isSubSegArray && !isSegmentArray ) {
				sidx = nif->getIndex( idx, 1 );
			} else if ( isSegmentArray ) {
				sidx = nif->getIndex( nif->getIndex( idx, l ), 1 );
			}
			s = sidx.row() + o;

			off = sidx.sibling( s - 1, 2 ).data().toInt() / 3;
			cnt = sidx.sibling( s, 2 ).data().toInt();
			numRec = sidx.sibling( s + 2, 2 ).data().toInt();

			auto recs = sidx.sibling( s + 3, 0 );
			for ( int i = 0; i < numRec; i++ ) {
				auto subrec = nif->getIndex( recs, i );
				int o = 0;
				if ( subrec.data( NifSkopeDisplayRole ).toString() != "Sub Segment" )
					o = 3; // Offset 3 rows for < 130 BSGeometrySegmentData

				qsizetype suboff = nif->getIndex( subrec, o, 2 ).data().toInt() / 3;
				qsizetype subcnt = nif->getIndex( subrec, o + 1, 2 ).data().toInt();

				if ( suboff < 0 ) {
					subcnt += suboff;
					suboff = 0;
				}
				subcnt = std::min< qsizetype >( subcnt, maxTris - suboff );
				if ( suboff >= maxTris || subcnt < 1 )
					continue;

				if ( scene->vkEdOvlActive && !scene->selecting ) {
					Shape::drawTriangles( suboff, subcnt, cols[(unsigned int) i % 7U] );
				} else {
					setGLColor( cols[(unsigned int) i % 7U] );
					WwBl::countGl( 1 ), context->fn->glDrawElements( GL_TRIANGLES, GLsizei( subcnt * 3 ),
													GL_UNSIGNED_SHORT, (void *) ( suboff * 6 ) );
				}
			}

			// Sub-segmentless Segments
			if ( numRec == 0 && cnt > 0 ) {
				if ( off < 0 ) {
					cnt += off;
					off = 0;
				}
				if ( off < maxTris && cnt > 0 ) {
					cnt = std::min< qsizetype >( cnt, maxTris - off );

					if ( scene->vkEdOvlActive && !scene->selecting ) {
						Shape::drawTriangles( off, cnt, cols[(unsigned int) ( idx.row() + l ) % 7U] );
					} else {
						setGLColor( cols[(unsigned int) ( idx.row() + l ) % 7U] );
						WwBl::countGl( 1 ), context->fn->glDrawElements( GL_TRIANGLES, GLsizei( cnt * 3 ),
														GL_UNSIGNED_SHORT, (void *) ( off * 6 ) );
					}
				}
			}
		}

	} else if ( n == "Bone Weights" ) {
		// Draw bone weights
		Shape::drawWeights( scene->currentIndex.parent().row() );

	} else if ( n == "NiSkinData" || n == "BSSkin::BoneData" ) {
		// Draw all bones' bounding spheres

		// Get shape block
		if ( nif->getBlockIndex( nif->getParent( nif->getParent( blk ) ) ) == iBlock ) {
			auto iBones = nif->getIndex( blk, "Bone List" );
			int ct = nif->rowCount( iBones );

			for ( int i = 0; i < ct; i++ ) {
				auto b = nif->getIndex( iBones, i );
				boneSphere( nif, b );
			}
		}

	} else if ( n == "Partitions" && n == p && !( partitions.isEmpty() || verts.isEmpty() ) ) {
		// Draw selected skin partition
		auto i = idx.row();
		qsizetype	k = 0;

		for ( int c = 0; c < partitions.size() && k < triangles.size(); c++ ) {
			scene->setGLColor( c != i ? scene->wireframeColor : scene->highlightColor );
			scene->setGLLineWidth( GLView::Settings::lineWidthWireframe );
			setUniforms( scene->setupProgram( "wireframe.prog", GL_TRIANGLES ) );

			const auto &	part = partitions.at( c );

			qsizetype	triCnt = part.triangles.size();
			triCnt = std::min< qsizetype >( triCnt, triangles.size() - k );
			if ( triCnt > 0 ) {
				if ( scene->vkEdOvlActive && !scene->selecting ) {
					scene->loadModelViewMatrix( viewTrans() );
					scene->drawTriangles( verts.constData(), size_t( verts.size() ), nullptr, false,
						GL_TRIANGLES, size_t( triCnt * 3 ), GL_UNSIGNED_SHORT, triangles.constData() + k );
				} else {
					WwBl::countGl( 1 ), context->fn->glDrawElements( GL_TRIANGLES, GLsizei( triCnt * 3 ),
													GL_UNSIGNED_SHORT, (void *) ( k * 6 ) );
				}
				k = k + triCnt;
			}
		}

	} else {
		// Draw bone bounding sphere
		if ( n == "Bone List" ) {
			if ( nif->isArray( idx ) ) {
				for ( int i = 0; i < nif->rowCount( idx ); i++ )
					boneSphere( nif, nif->getIndex( idx, i ) );
			} else {
				boneSphere( nif, idx );
			}
			bindShape();
		}

		// General wireframe
		if ( !scene->objSelActive && blk == iBlock && idx != iData && p != "Vertex Data" && p != "Vertices" && n != "Triangles" )
			Shape::drawWireframe( scene->wireframeColor );
	}

	glDisable( GL_POLYGON_OFFSET_FILL );
	glDisable( GL_POLYGON_OFFSET_LINE );
	glDisable( GL_POLYGON_OFFSET_POINT );
}

BoundSphere BSShape::bounds() const
{
	if ( needUpdateBounds ) {
		needUpdateBounds = false;
		if ( verts.size() ) {
			boundSphere = BoundSphere( verts );
		} else {
			boundSphere = dataBound;
		}
	}

	return worldTrans() * boundSphere;
}

// lane FARHOLE2: a far shape the stream registered drops its triangles centred in a loaded near cell (the copy only;
// the arrays beside the document stay whole, so a cell that leaves gets them back on the next take)
void BSShape::wwFarMask( const NifModel * nif )
{
	const int b = nif->getBlockNumber( iBlock );
	if ( CellFarHide::maskRegistered( nif, b ) )
		CellFarHide::applyMask( nif, b, restWorldTrans(), verts, triangles );
}

void BSShape::updateLodLevel()
{
	auto	nif = scene->nifModel;
	qsizetype	numTriangles = triangles.size();
	if ( isLOD && nif && numTriangles > 0 ) {
		auto lod0 = nif->get<uint>( iBlock, "LOD0 Size" );
		auto lod1 = nif->get<uint>( iBlock, "LOD1 Size" );
		auto lod2 = nif->get<uint>( iBlock, "LOD2 Size" );

		// If Level2, render all
		// If Level1, also render Level0
		numTriangles = 0;
		switch ( scene->lodLevel ) {
		case Scene::Level0:
			numTriangles = qsizetype( lod2 );
			[[fallthrough]];
		case Scene::Level1:
			numTriangles += qsizetype( lod1 );
			[[fallthrough]];
		case Scene::Level2:
		default:
			numTriangles += qsizetype( lod0 );
			break;
		}
		numTriangles = std::clamp< qsizetype >( numTriangles, 0, triangles.size() );
	}
	lodTriangleCount = numTriangles;
}
