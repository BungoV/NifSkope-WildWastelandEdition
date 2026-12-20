#include "io/pbrmfile.h"

#include <QFile>
#include <cmath>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>


//! 64 MiB, per the spec.
static constexpr qint64 PBRM_MAX_PAYLOAD = 64 * 1024 * 1024;

//! Capabilities this build provides, as semantic name -> version. A requirement
//! naming anything else, or a higher version, fails closed.
static bool pbrmProvides( const QString & name, int version )
{
	if ( name == QLatin1String( "standard.primaryUv" ) )
		return version <= 1;
	if ( name == QLatin1String( "standard.thinWalled" ) )	// lane IMPOSTORSSS3: v1, the root thinWalled (not renamed in v7)
		return version <= 1;
	if ( name == QLatin1String( "standard.openPbrNames" ) )	// PBRM v7: every key below is read under its OpenPBR name (keymap7/map.tsv)
		return version <= 1;
	if ( name == QLatin1String( "standard.openPbrInputs" ) )	// PBRM v7: packed inputs/textures array
		return version <= 1;
	return false;
}


bool pbrmNormalisePath( const QString & authored, QString & out )
{
	out.clear();
	QString p = authored.trimmed();
	if ( p.isEmpty() )
		return false;			// "no texture", not an error

	p.replace( QLatin1Char( '/' ), QLatin1Char( '\\' ) );

	// Reject before collapsing, so a rejected shape cannot be normalised into an
	// accepted one: drive-qualified (C:\), UNC (\\host), root-qualified (\x) and
	// any parent traversal.
	if ( p.size() >= 2 && p.at( 1 ) == QLatin1Char( ':' ) )
		return false;
	if ( p.startsWith( QLatin1String( "\\\\" ) ) )
		return false;
	if ( p.startsWith( QLatin1Char( '\\' ) ) )
		return false;
	for ( const QString & seg : p.split( QLatin1Char( '\\' ) ) ) {
		if ( seg == QLatin1String( ".." ) )
			return false;
	}

	while ( p.startsWith( QLatin1String( ".\\" ) ) )
		p.remove( 0, 2 );
	while ( p.contains( QLatin1String( "\\\\" ) ) )
		p.replace( QLatin1String( "\\\\" ), QLatin1String( "\\" ) );

	p = p.toLower();

	// A leading "textures\" is optional so both authoring conventions resolve to
	// the same key.
	if ( p.startsWith( QLatin1String( "textures\\" ) ) )
		p.remove( 0, 9 );

	if ( p.isEmpty() )
		return false;

	out = p;
	return true;
}


static float pbrmNumber( const QJsonObject & values, const char * key, float dflt )
{
	const QJsonValue v = values.value( QLatin1String( key ) );
	return v.isDouble() ? float( v.toDouble() ) : dflt;
}

static bool pbrmBool( const QJsonObject & values, const char * key, bool dflt )
{
	const QJsonValue v = values.value( QLatin1String( key ) );
	return v.isBool() ? v.toBool() : dflt;
}

//! "#rrggbb" -> linear-ish float triple (kept as authored sRGB values).
static void pbrmColor( const QJsonObject & values, const char * key, float * rgb )
{
	const QJsonValue v = values.value( QLatin1String( key ) );
	if ( v.isArray() ) {
		const QJsonArray a = v.toArray();
		if ( a.size() >= 3 && a.at( 0 ).isDouble() && a.at( 1 ).isDouble() && a.at( 2 ).isDouble() ) {
			rgb[0] = qBound( 0.0f, float( a.at( 0 ).toDouble() ), 1.0f );
			rgb[1] = qBound( 0.0f, float( a.at( 1 ).toDouble() ), 1.0f );
			rgb[2] = qBound( 0.0f, float( a.at( 2 ).toDouble() ), 1.0f );
		}
		return;
	}
	if ( !v.isString() )
		return;
	QString s = v.toString().trimmed();
	if ( s.startsWith( QLatin1Char( '#' ) ) )
		s.remove( 0, 1 );
	if ( s.size() < 6 )
		return;
	bool okR = false, okG = false, okB = false;
	int r = s.mid( 0, 2 ).toInt( &okR, 16 );
	int g = s.mid( 2, 2 ).toInt( &okG, 16 );
	int b = s.mid( 4, 2 ).toInt( &okB, 16 );
	if ( okR && okG && okB ) {
		rgb[0] = float( r ) / 255.0f;
		rgb[1] = float( g ) / 255.0f;
		rgb[2] = float( b ) / 255.0f;
	}
}

//! Resolve one texture slot: enabled + a valid path is what makes it samplable.
static PbrmMaterial::Slot pbrmSlot( const QJsonObject & uv, const char * socket,
                                    QJsonObject & valuesOut, QStringList & diags )
{
	PbrmMaterial::Slot slot;
	valuesOut = QJsonObject();

	const QJsonValue sv = uv.value( QLatin1String( socket ) );
	if ( !sv.isObject() )
		return slot;
	const QJsonObject so = sv.toObject();

	slot.enabled = so.value( QStringLiteral( "enabled" ) ).toBool( false );
	slot.path = so.value( QStringLiteral( "path" ) ).toString();
	valuesOut = so.value( QStringLiteral( "values" ) ).toObject();

	if ( !slot.path.trimmed().isEmpty() ) {
		slot.pathValid = pbrmNormalisePath( slot.path, slot.lookupPath );
		if ( !slot.pathValid ) {
			// Per the spec this disables the slot and reports a diagnostic; it
			// does NOT make the envelope unparsable.
			diags.append( QStringLiteral( "%1: unusable texture path \"%2\"" )
				.arg( QLatin1String( socket ), slot.path ) );
		}
	}
	return slot;
}


PbrmMaterial pbrmParse( const QByteArray & bytes )
{
	PbrmMaterial m;

	if ( bytes.size() < 12 ) {
		m.error = QStringLiteral( "too short to hold a PBRM envelope" );
		return m;
	}
	if ( !bytes.startsWith( QByteArray( "PBRM", 4 ) ) ) {
		m.error = QStringLiteral( "bad magic (expected PBRM)" );
		return m;
	}

	const uchar * u = reinterpret_cast<const uchar *>( bytes.constData() );
	auto le32 = [u]( int off ) -> quint32 {
		return quint32( u[off] ) | ( quint32( u[off + 1] ) << 8 )
			| ( quint32( u[off + 2] ) << 16 ) | ( quint32( u[off + 3] ) << 24 );
	};

	m.envelopeVersion = int( le32( 4 ) );
	// PBRM v6 and v7 envelopes are both supported; v4/v5 files are migrated by pbrm.exe before they reach us.
	if ( m.envelopeVersion != 6 && m.envelopeVersion != 7 ) {
		m.error = QStringLiteral( "unsupported envelope version %1" ).arg( m.envelopeVersion );
		return m;
	}

	const qint64 declared = qint64( le32( 8 ) );
	if ( declared > PBRM_MAX_PAYLOAD ) {
		m.error = QStringLiteral( "payload %1 exceeds the 64 MiB cap" ).arg( declared );
		return m;
	}
	// Must consume the rest EXACTLY — truncation and trailing bytes are errors.
	if ( declared != bytes.size() - 12 ) {
		m.error = QStringLiteral( "payload size %1 does not match the %2 bytes present" )
			.arg( declared ).arg( bytes.size() - 12 );
		return m;
	}

	QJsonParseError perr {};
	const QJsonDocument doc = QJsonDocument::fromJson( bytes.mid( 12 ), &perr );
	if ( perr.error != QJsonParseError::NoError || !doc.isObject() ) {
		m.error = QStringLiteral( "malformed JSON payload: %1" ).arg( perr.errorString() );
		return m;
	}
	const QJsonObject root = doc.object();

	if ( root.value( QStringLiteral( "schema" ) ).toString() != QLatin1String( "FO4.PBRM.Material" ) ) {
		m.error = QStringLiteral( "unknown schema" );
		return m;
	}
	const QJsonValue sver = root.value( QStringLiteral( "schemaVersion" ) );
	// schemaVersion must equal the envelope version (PBRM-v6.md; FO4CS
	// PBRM.cpp:1199) -- a v5 payload in a v6 envelope is not a v6 material.
	if ( !sver.isDouble() || sver.toDouble() != double( m.envelopeVersion ) ) {
		m.error = QStringLiteral( "schemaVersion does not match envelope version %1" ).arg( m.envelopeVersion );
		return m;
	}
	m.shader = root.value( QStringLiteral( "shader" ) ).toString();
	if ( m.shader.trimmed().isEmpty() ) {
		m.error = QStringLiteral( "empty shader name" );
		return m;
	}

	// requirements: any capability we do not provide fails CLOSED. Checked before
	// the shader family so a Standard document with a future requirement is not
	// rendered as if it were plain Standard.
	const QJsonValue reqv = root.value( QStringLiteral( "requirements" ) );
	if ( reqv.isObject() ) {
		const QJsonObject req = reqv.toObject();
		for ( auto it = req.constBegin(); it != req.constEnd(); ++it ) {
			if ( !it.value().isDouble() || it.value().toInt() <= 0 ) {
				m.error = QStringLiteral( "malformed requirement version for \"%1\"" ).arg( it.key() );
				return m;
			}
			if ( !pbrmProvides( it.key(), it.value().toInt() ) ) {
				m.unsupported = true;
				m.diagnostics.append( QStringLiteral( "requires %1 v%2, not provided" )
					.arg( it.key() ).arg( it.value().toInt() ) );
			}
		}
	}

	// An unknown shader family is VALID but unsupported — never coerce it to Standard.
	const QString canon = m.shader.trimmed();
	if ( canon.compare( QLatin1String( "Standard" ), Qt::CaseInsensitive ) != 0
		&& canon.compare( QLatin1String( "Advanced Subsurface" ), Qt::CaseInsensitive ) != 0 ) {
		m.unsupported = true;
		m.diagnostics.append( QStringLiteral( "shader family \"%1\" is not in the supported slice" ).arg( m.shader ) );
	}
	m.shader = canon;

	const QJsonValue bentVal = root.value( QStringLiteral( "hlodBentNormalInNormalBA" ) );
	if ( !bentVal.isUndefined() && !bentVal.isNull() ) {
		if ( !bentVal.isBool() ) {
			m.error = QStringLiteral( "root member 'hlodBentNormalInNormalBA' must be Boolean" );
			return m;
		}
		m.hlodBentNormalInNormalBA = bentVal.toBool();
	}
	const QJsonValue skyVisVal = root.value( QStringLiteral( "hlodSkyVisPath" ) );
	if ( skyVisVal.isString() ) {
		const QString p = skyVisVal.toString().trimmed();
		if ( !p.isEmpty() ) {
			m.hlodSkyVis.enabled = true;
			m.hlodSkyVis.path = p;
			m.hlodSkyVis.pathValid = pbrmNormalisePath( p, m.hlodSkyVis.lookupPath );
			if ( !m.hlodSkyVis.pathValid ) {
				m.diagnostics.append( QStringLiteral( "hlodSkyVisPath: unusable texture path \"%1\"" ).arg( p ) );
			}
		}
	}

	// Wave 279: Canonical PBRM v7 packed-inputs routing table (1:1 with Fusion Shaders PBRM.cpp CompileV7PbrInputs)
	if ( m.envelopeVersion == 7 && root.value( QStringLiteral( "inputs" ) ).isObject() ) {
		m.isV7 = true;
		const QJsonObject inputs = root.value( QStringLiteral( "inputs" ) ).toObject();
		const QJsonArray textures = root.value( QStringLiteral( "textures" ) ).toArray();

		auto makeV7Slot = [&]( const QString & rawPath ) -> PbrmMaterial::Slot {
			PbrmMaterial::Slot s;
			if ( rawPath.isEmpty() ) return s;
			s.enabled = true;
			s.path = rawPath;
			s.pathValid = pbrmNormalisePath( rawPath, s.lookupPath );
			if ( !s.pathValid )
				m.diagnostics.append( QStringLiteral( "v7 texture: unusable path \"%1\"" ).arg( rawPath ) );
			return s;
		};

		// 1. Deduplicated textures[0..5]
		const int texCount = std::min( int( textures.size() ), PbrmMaterial::kV7MaxTextures );
		m.v7TextureCount = texCount;
		for ( int i = 0; i < texCount; i++ ) {
			const QString p = textures.at( i ).toString().trimmed();
			if ( !p.isEmpty() )
				m.v7Textures[i] = makeV7Slot( p );
		}

		struct V7Bind {
			int tex = -1;
			quint8 ch = 0;        // 0=r, 1=g, 2=b, 3=a
			quint8 colorMode = 0; // 0=rgb, 1=rrr, 2=ggg, 3=bbb, 4=aaa
			bool srgb = false;
			bool valid() const { return tex >= 0; }
		};
		auto readBind = [&]( const char * key ) -> V7Bind {
			V7Bind b;
			const QJsonValue v = inputs.value( QLatin1StringView( key ) );
			if ( !v.isObject() ) return b;
			const QJsonObject o = v.toObject();
			const QJsonValue tv = o.value( QStringLiteral( "tex" ) );
			if ( !tv.isDouble() ) return b;
			const int idx = tv.toInt( -1 );
			if ( idx < 0 || idx >= texCount || !m.v7Textures[idx].pathValid ) return b;
			b.tex = idx;
			b.srgb = o.value( QStringLiteral( "srgb" ) ).toBool( false );
			const QString swz = o.value( QStringLiteral( "swizzle" ) ).toString( QStringLiteral( "r" ) ).trimmed().toLower();
			if ( !swz.isEmpty() ) {
				const QChar c0 = swz.at( 0 );
				b.ch = ( c0 == QLatin1Char( 'g' ) ) ? 1u : ( c0 == QLatin1Char( 'b' ) ) ? 2u : ( c0 == QLatin1Char( 'a' ) ) ? 3u : 0u;
				if ( swz == QLatin1String( "rgb" ) || swz == QLatin1String( "rgba" ) ) b.colorMode = 0u;
				else if ( swz == QLatin1String( "r" ) || swz == QLatin1String( "rrr" ) ) b.colorMode = 1u;
				else if ( swz == QLatin1String( "g" ) || swz == QLatin1String( "ggg" ) ) b.colorMode = 2u;
				else if ( swz == QLatin1String( "b" ) || swz == QLatin1String( "bbb" ) ) b.colorMode = 3u;
				else if ( swz == QLatin1String( "a" ) || swz == QLatin1String( "aaa" ) ) b.colorMode = 4u;
				else b.colorMode = 0u;
			}
			return b;
		};
		auto packRoute = []( int texIdx, quint8 chOrMode ) -> quint8 {
			if ( texIdx < 0 || texIdx >= PbrmMaterial::kV7MaxTextures )
				return PbrmMaterial::kV7RouteNone;
			return quint8( ( quint8( texIdx ) & 0x0Fu ) | ( ( chOrMode & 0x0Fu ) << 4 ) );
		};
		auto packWord = []( quint8 b0, quint8 b1, quint8 b2, quint8 b3 ) -> quint32 {
			return quint32( b0 ) | ( quint32( b1 ) << 8 ) | ( quint32( b2 ) << 16 ) | ( quint32( b3 ) << 24 );
		};

		quint32 f = 0u;
		quint32 v7Flags = PbrmMaterial::kV7FlagActive;
		if ( m.hlodBentNormalInNormalBA )
			v7Flags |= PbrmMaterial::kV7FlagHlodBentNormalInNormalBA;

		// 2. Base layer
		const V7Bind baseBind = readBind( "base_color" );
		const V7Bind opacityBind = readBind( "geometry_opacity" );
		if ( baseBind.valid() ) {
			m.baseColor = m.v7Textures[baseBind.tex];
			m.overrideColor = false;
			f |= PbrmMaterial::BaseColorTexture;
			if ( baseBind.colorMode != 0 && baseBind.srgb )
				v7Flags |= PbrmMaterial::kV7FlagBaseColorGraySrgb;
		} else {
			m.overrideColor = true;
			pbrmColor( inputs, "base_color", m.baseColorRGB );
		}
		if ( opacityBind.valid() ) {
			m.overrideOpacity = false;
			f |= PbrmMaterial::OpacityTexture;
		} else {
			m.overrideOpacity = true;
			m.opacity = qBound( 0.0f, pbrmNumber( inputs, "geometry_opacity", 1.0f ), 1.0f );
		}
		pbrmColor( inputs, "base_color_tint", m.baseColorTint );
		m.baseWeight = qBound( 0.0f, pbrmNumber( inputs, "base_weight", 1.0f ), 1.0f );
		m.diffuseRoughness = qBound( 0.0f, pbrmNumber( inputs, "base_diffuse_roughness", 0.0f ), 1.0f );

		// 3. Normal & height
		const V7Bind normalBind = readBind( "geometry_normal" );
		const V7Bind heightBind = readBind( "geometry_height" );
		m.normalStrength = qBound( 0.0f, pbrmNumber( inputs, "geometry_normal_strength", 1.0f ), 8.0f );
		if ( normalBind.valid() ) {
			m.normal = m.v7Textures[normalBind.tex];
			m.overrideNormal = false;
			f |= PbrmMaterial::NormalTexture;
		} else {
			m.overrideNormal = true;
		}
		if ( heightBind.valid() ) {
			m.heightInBlue = true;
			f |= PbrmMaterial::NormalHeightBlue;
		}

		// 4. Surface (roughness, metalness, AO, specular_weight)
		const V7Bind roughBind = readBind( "specular_roughness" );
		const V7Bind metalBind = readBind( "base_metalness" );
		const V7Bind aoBind = readBind( "ambient_occlusion" );
		const V7Bind specWeightBind = readBind( "specular_weight" );
		if ( roughBind.valid() ) {
			m.overrideRoughness = false;
			f |= PbrmMaterial::RmaosTexture | PbrmMaterial::RmaosRoughness;
		} else {
			m.overrideRoughness = true;
			m.roughness = qBound( 0.04f, pbrmNumber( inputs, "specular_roughness", 0.5f ), 1.0f );
		}
		if ( metalBind.valid() ) {
			m.overrideMetallic = false;
			f |= PbrmMaterial::RmaosTexture | PbrmMaterial::RmaosMetallic;
		} else {
			m.overrideMetallic = true;
			m.metallic = qBound( 0.0f, pbrmNumber( inputs, "base_metalness", 0.0f ), 1.0f );
		}
		if ( aoBind.valid() ) {
			m.overrideAo = false;
			f |= PbrmMaterial::RmaosTexture | PbrmMaterial::RmaosAo;
		} else {
			m.overrideAo = true;
			m.ao = qBound( 0.0f, pbrmNumber( inputs, "ambient_occlusion", 1.0f ), 1.0f );
		}
		if ( specWeightBind.valid() ) {
			m.overrideSpecularWeight = false;
			f |= PbrmMaterial::RmaosTexture | PbrmMaterial::RmaosSpecularWeight;
		} else {
			m.overrideSpecularWeight = true;
			m.specularWeight = qBound( 0.0f, pbrmNumber( inputs, "specular_weight", 1.0f ), 1.0f );
		}

		// Legacy 3-slot rmaos + v7Swizzle fallback for any older consumer still inspecting m.rmaos / m.v7Swizzle
		int rmaosIdx = -1;
		for ( const V7Bind & b : { roughBind, metalBind, aoBind, specWeightBind } ) {
			if ( b.valid() && b.tex != baseBind.tex && b.tex != normalBind.tex ) {
				rmaosIdx = b.tex;
				break;
			}
		}
		if ( rmaosIdx < 0 ) {
			for ( const V7Bind & b : { roughBind, metalBind, aoBind, specWeightBind } ) {
				if ( b.valid() ) {
					rmaosIdx = b.tex;
					break;
				}
			}
		}
		if ( rmaosIdx >= 0 )
			m.rmaos = m.v7Textures[rmaosIdx];
		auto legacySlot = [&]( int ti ) -> int {
			if ( ti == baseBind.tex && baseBind.valid() ) return 1;
			if ( ti == normalBind.tex && normalBind.valid() ) return 2;
			if ( ti == rmaosIdx && rmaosIdx >= 0 ) return 0;
			return -1;
		};
		quint32 swPack = 0x10000u;
		if ( legacySlot( roughBind.tex ) >= 0 )      swPack |= quint32( ( ( legacySlot( roughBind.tex ) << 2 ) | roughBind.ch ) & 15 ) << 0;
		if ( legacySlot( metalBind.tex ) >= 0 )      swPack |= quint32( ( ( legacySlot( metalBind.tex ) << 2 ) | metalBind.ch ) & 15 ) << 4;
		if ( legacySlot( aoBind.tex ) >= 0 )         swPack |= quint32( ( ( legacySlot( aoBind.tex ) << 2 ) | aoBind.ch ) & 15 ) << 8;
		if ( legacySlot( specWeightBind.tex ) >= 0 ) swPack |= quint32( ( ( legacySlot( specWeightBind.tex ) << 2 ) | specWeightBind.ch ) & 15 ) << 12;
		m.v7Swizzle = swPack;

		// 5. Specular color & IOR
		const V7Bind specColorBind = readBind( "specular_color" );
		const V7Bind specIorBind = readBind( "specular_ior" );
		m.specularIorMax = qBound( 1.0f, pbrmNumber( inputs, "specular_ior_max", 4.25f ), 10.0f );
		if ( specColorBind.valid() ) {
			m.specularColor = m.v7Textures[specColorBind.tex];
			m.overrideSpecularColor = false;
			f |= PbrmMaterial::SpecularColorTexture;
		} else {
			m.overrideSpecularColor = true;
			pbrmColor( inputs, "specular_color", m.specularTint );
		}
		if ( specIorBind.valid() ) {
			if ( !m.specularColor.enabled ) m.specularColor = m.v7Textures[specIorBind.tex];
			m.overrideSpecularIor = false;
			f |= PbrmMaterial::SpecularIorTexture;
		} else {
			m.overrideSpecularIor = true;
			m.specularIor = qBound( 1.0f, pbrmNumber( inputs, "specular_ior", 1.5f ), 4.25f );
		}

		// 6. Emission
		const V7Bind emisColorBind = readBind( "emission_color" );
		const V7Bind emisMaskBind = readBind( "emission_mask" );
		if ( emisColorBind.valid() ) {
			m.emissive = m.v7Textures[emisColorBind.tex];
			m.overrideEmissiveColor = false;
			f |= PbrmMaterial::EmissiveTexture;
		} else {
			m.overrideEmissiveColor = true;
			pbrmColor( inputs, "emission_color", m.emissiveRGB );
		}
		if ( emisMaskBind.valid() ) {
			if ( !m.emissive.enabled ) m.emissive = m.v7Textures[emisMaskBind.tex];
			m.overrideEmissiveMask = false;
			f |= PbrmMaterial::EmissiveTexture;
		} else {
			m.overrideEmissiveMask = true;
			m.emissiveMask = qBound( 0.0f, pbrmNumber( inputs, "emission_mask", 1.0f ), 1.0f );
		}
		m.emissiveIntensity = qBound( 0.0f, pbrmNumber( inputs, "emission_luminance", 0.0f ), 100000.0f ) / 100.0f;

		// 7. Subsurface & thin-walled
		bool thinWalled = false;
		bool hasThin = false;
		if ( root.value( QStringLiteral( "geometry_thin_walled" ) ).isBool() ) {
			thinWalled = root.value( QStringLiteral( "geometry_thin_walled" ) ).toBool();
			hasThin = true;
		} else if ( root.value( QStringLiteral( "thinWalled" ) ).isBool() ) {
			thinWalled = root.value( QStringLiteral( "thinWalled" ) ).toBool();
			hasThin = true;
		} else if ( inputs.value( QStringLiteral( "geometry_thin_walled" ) ).isBool() ) {
			thinWalled = inputs.value( QStringLiteral( "geometry_thin_walled" ) ).toBool();
			hasThin = true;
		}
		if ( hasThin ) {
			m.thinWalled = thinWalled;
			m.thinWalledSource = thinWalled ? 1 : 0;
		}
		const V7Bind sssColorBind = readBind( "subsurface_color" );
		const V7Bind sssWeightBind = readBind( "subsurface_weight" );
		const V7Bind sssThickBind = readBind( "subsurface_thickness" );
		const V7Bind sssAnisoBind = readBind( "subsurface_scatter_anisotropy" );
		m.subsurfaceUseBaseColor = pbrmBool( inputs, "subsurface_use_base_color", false );
		m.subsurfaceBaseColorSaturation = qBound( 0.0f, pbrmNumber( inputs, "subsurface_base_color_saturation", 2.0f ), 4.0f );
		m.subsurfaceBaseColorBrightness = qBound( 0.0f, pbrmNumber( inputs, "subsurface_base_color_brightness", 1.0f ), 4.0f );
		if ( !sssColorBind.valid() )
			pbrmColor( inputs, "subsurface_color", m.subsurfaceScatterTint );
		if ( sssWeightBind.valid() ) {
			m.subsurface = m.v7Textures[sssWeightBind.tex];
			m.overrideSubsurfaceWeight = false;
			m.subsurfaceWeight = 1.0f;
			f |= PbrmMaterial::SubsurfaceTexture;
		} else {
			if ( sssColorBind.valid() && !m.subsurface.enabled )
				m.subsurface = m.v7Textures[sssColorBind.tex];
			m.overrideSubsurfaceWeight = true;
			m.subsurfaceWeight = qBound( 0.0f, pbrmNumber( inputs, "subsurface_weight", 0.0f ), 1.0f );
		}
		m.subsurfaceThickness = sssThickBind.valid() ? 1.0f : qBound( 0.0f, pbrmNumber( inputs, "subsurface_thickness", 1.0f ), 1.0f );
		m.subsurfaceAnisotropy = sssAnisoBind.valid() ? 0.0f : qBound( -1.0f, pbrmNumber( inputs, "subsurface_scatter_anisotropy", 0.0f ), 1.0f );
		m.transmissionWeight = qBound( 0.0f, pbrmNumber( inputs, "transmission_weight", 0.0f ), 1.0f );
		pbrmColor( inputs, "transmission_color", m.transmissionColor );

		// 8. Tint masks (tint_mask_1..4 + tint_color_r/g/b/a)
		static const char * const kTintMaskKeys[4] = { "tint_mask_1", "tint_mask_2", "tint_mask_3", "tint_mask_4" };
		static const char * const kTintColorKeys[4] = { "tint_color_r", "tint_color_g", "tint_color_b", "tint_color_a" };
		V7Bind tintBinds[4];
		bool anyTint = false;
		for ( int c = 0; c < 4; c++ ) {
			tintBinds[c] = readBind( kTintMaskKeys[c] );
			pbrmColor( inputs, kTintColorKeys[c], m.tintColor[c] );
			if ( tintBinds[c].valid() ) {
				if ( !m.tintMask.enabled ) m.tintMask = m.v7Textures[tintBinds[c].tex];
				m.tintUseTexture[c] = true;
				m.tintMaskConst[c] = 0.0f;
				anyTint = true;
			} else {
				m.tintUseTexture[c] = false;
				m.tintMaskConst[c] = qBound( 0.0f, pbrmNumber( inputs, kTintMaskKeys[c], 0.0f ), 1.0f );
				if ( m.tintMaskConst[c] > 0.0f ) anyTint = true;
			}
		}
		m.tintEnabled = anyTint;
		if ( anyTint ) {
			const QString ov = inputs.value( QStringLiteral( "tint_overlap" ) ).toString( QStringLiteral( "Normalize" ) );
			m.tintOverlap = ( ov.compare( QLatin1String( "Add" ), Qt::CaseInsensitive ) == 0 ) ? 1
				: ( ov.startsWith( QLatin1String( "Priority" ), Qt::CaseInsensitive ) ? 2 : 0 );
		}

		// 9. OpenPBR coat / fuzz / thin-film constants
		m.coatWeight = qBound( 0.0f, pbrmNumber( inputs, "coat_weight", 0.0f ), 1.0f );
		pbrmColor( inputs, "coat_color", m.coatColor );
		m.coatRoughness = qBound( 0.0f, pbrmNumber( inputs, "coat_roughness", 0.0f ), 1.0f );
		m.coatIor = qBound( 1.0f, pbrmNumber( inputs, "coat_ior", 1.6f ), 3.0f );
		m.coatDarkening = qBound( 0.0f, pbrmNumber( inputs, "coat_darkening", 1.0f ), 1.0f );
		m.fuzzWeight = qBound( 0.0f, pbrmNumber( inputs, "fuzz_weight", 0.0f ), 1.0f );
		pbrmColor( inputs, "fuzz_color", m.fuzzColor );
		m.fuzzRoughness = qBound( 0.0f, pbrmNumber( inputs, "fuzz_roughness", 0.5f ), 1.0f );
		m.filmWeight = qBound( 0.0f, pbrmNumber( inputs, "thin_film_weight", 0.0f ), 1.0f );
		m.filmThickness = qBound( 0.0f, pbrmNumber( inputs, "thin_film_thickness", 0.5f ), 10.0f );
		m.filmIor = qBound( 1.0f, pbrmNumber( inputs, "thin_film_ior", 1.4f ), 3.0f );

		// 10. Settings (Transparency/Composition, Transparency/Depth, Shading/Core)
		{
			const QJsonObject settings = root.value( QStringLiteral( "settings" ) ).toObject();
			const QJsonObject comp = settings.value( QStringLiteral( "Transparency/Composition" ) ).toObject();
			const QString mode = comp.value( QStringLiteral( "mode" ) ).toString().trimmed();
			static const char * const modes[8] = { "Opaque", "Alpha Test", "Alpha Blend", "Premultiplied",
				"Additive", "Multiply", "Physical Transmission", "Dedicated Water Pass" };
			m.composition = 0;
			for ( int k = 0; k < 8; k++ )
				if ( mode.compare( QLatin1StringView( modes[k] ), Qt::CaseInsensitive ) == 0 )
					m.composition = k;
			m.globalOpacity = qBound( 0.0f, pbrmNumber( comp, "alpha", 1.0f ), 1.0f );
			m.alphaThreshold = qBound( 0.0f, pbrmNumber( comp, "threshold", 0.5f ), 1.0f );
			m.alphaSourceConstant = comp.value( QStringLiteral( "alphaSource" ) ).toString()
				.compare( QLatin1StringView( "Constant" ), Qt::CaseInsensitive ) == 0;
			const QJsonObject depth = settings.value( QStringLiteral( "Transparency/Depth" ) ).toObject();
			m.depthWrite = pbrmBool( depth, "depthWrite", pbrmBool( comp, "depthWrite", m.composition <= 1 ) );
			m.twoSided = pbrmBool( settings.value( QStringLiteral( "Shading/Core" ) ).toObject(), "twoSided", false );
		}

		// 11. Pack canonical per-input (tex, ch/mode) routing words (1:1 with Fusion Shaders PBRM.cpp:1775-1802)
		m.v7Routing0[0] = v7Flags;
		m.v7Routing0[1] = packWord(
			packRoute( baseBind.tex, baseBind.colorMode ),
			packRoute( opacityBind.tex, opacityBind.ch ),
			packRoute( normalBind.tex, 0u ),
			packRoute( heightBind.tex, heightBind.ch ) );
		m.v7Routing0[2] = packWord(
			packRoute( roughBind.tex, roughBind.ch ),
			packRoute( metalBind.tex, metalBind.ch ),
			packRoute( aoBind.tex, aoBind.ch ),
			packRoute( specWeightBind.tex, specWeightBind.ch ) );
		m.v7Routing0[3] = packWord(
			packRoute( emisColorBind.tex, emisColorBind.colorMode ),
			packRoute( emisMaskBind.tex, emisMaskBind.ch ),
			packRoute( sssColorBind.tex, sssColorBind.colorMode ),
			packRoute( sssWeightBind.tex, sssWeightBind.ch ) );
		m.v7Routing1[0] = packWord(
			packRoute( specColorBind.tex, specColorBind.colorMode ),
			packRoute( specIorBind.tex, specIorBind.ch ),
			packRoute( sssThickBind.tex, sssThickBind.ch ),
			packRoute( sssAnisoBind.tex, sssAnisoBind.ch ) );
		m.v7Routing1[1] = packWord(
			packRoute( tintBinds[0].tex, tintBinds[0].ch ),
			packRoute( tintBinds[1].tex, tintBinds[1].ch ),
			packRoute( tintBinds[2].tex, tintBinds[2].ch ),
			packRoute( tintBinds[3].tex, tintBinds[3].ch ) );
		m.v7Routing1[2] = 0u;
		m.v7Routing1[3] = 0u;

		m.features = f;
		m.ok = !m.unsupported;
		return m;
	}

	const QJsonObject uv = root.value( QStringLiteral( "primaryUv" ) ).toObject();
	QJsonObject vBase, vNorm, vRmaos, vEmis;
	m.baseColor = pbrmSlot( uv, "primaryBaseColor", vBase, m.diagnostics );
	m.normal    = pbrmSlot( uv, "primaryNormal", vNorm, m.diagnostics );
	m.rmaos     = pbrmSlot( uv, "primaryRmaos", vRmaos, m.diagnostics );
	m.emissive  = pbrmSlot( uv, "primaryEmissive", vEmis, m.diagnostics );

	auto samplable = []( const PbrmMaterial::Slot & s ) {
		return s.enabled && s.pathValid;
	};

	// Constants. A missing texture forces its positive overrides on, so the
	// constant applies — with the documented exemption for porosity, whose
	// absence has a meaningful derived value instead. When a slot carries a
	// valid enabled texture and the override key is omitted (sparse v6 JSON
	// emitted by pbrm.exe convert), default to sampling the map, matching the
	// editor preview (materialpreviewwidget.cpp:502-543).
	m.overrideColor = pbrmBool( vBase, "base_color_override", !samplable( m.baseColor ) ) || !samplable( m.baseColor );
	pbrmColor( vBase, "base_color", m.baseColorRGB );
	m.overrideOpacity = pbrmBool( vBase, "geometry_opacity_override", !samplable( m.baseColor ) ) || !samplable( m.baseColor );
	m.opacity = pbrmNumber( vBase, "geometry_opacity", 1.0f );
	m.diffuseRoughness = qBound( 0.0f, pbrmNumber( vBase, "base_diffuse_roughness", 0.0f ), 1.0f );

	m.overrideNormal = pbrmBool( vNorm, "geometry_normal_override", !samplable( m.normal ) ) || !samplable( m.normal );
	m.normalStrength = pbrmNumber( vNorm, "geometry_normal_strength", 1.0f );
	m.heightInBlue = pbrmBool( vNorm, "geometry_height_in_blue", false );
	m.curvatureInAlpha = vNorm.value( QStringLiteral( "geometry_normal_alpha_carries" ) ).toString()
		.compare( QLatin1String( "Curvature" ), Qt::CaseInsensitive ) == 0;
	m.cavitySpecOcclusion = pbrmNumber( vNorm, "geometry_cavity_specular_occlusion", 1.0f );

	m.overrideRoughness = pbrmBool( vRmaos, "specular_roughness_override", !samplable( m.rmaos ) ) || !samplable( m.rmaos );
	m.roughness = pbrmNumber( vRmaos, "specular_roughness", 0.5f );
	m.overrideMetallic = pbrmBool( vRmaos, "base_metalness_override", !samplable( m.rmaos ) ) || !samplable( m.rmaos );
	m.metallic = pbrmNumber( vRmaos, "base_metalness", 0.0f );
	m.overrideAo = pbrmBool( vRmaos, "ambient_occlusion_override", !samplable( m.rmaos ) ) || !samplable( m.rmaos );
	m.ao = pbrmNumber( vRmaos, "ambient_occlusion", 1.0f );
	// RMAOS alpha: the OpenPBR specular WEIGHT, [0,1], default 1, sampled only while
	// rmaos_alpha_carries is "Specular Weight" (the default) and the override is off.
	m.alphaCarries = vRmaos.value( QStringLiteral( "rmaos_alpha_carries" ) ).toString( QStringLiteral( "Specular Weight" ) );
	const bool alphaIsWeight = m.alphaCarries.compare( QLatin1String( "Specular Weight" ), Qt::CaseInsensitive ) == 0;
	const bool alphaIsPorosity = m.alphaCarries.compare( QLatin1String( "Porosity" ), Qt::CaseInsensitive ) == 0;
	m.specularWeight = qBound( 0.0f, pbrmNumber( vRmaos, "specular_weight", 1.0f ), 1.0f );
	m.overrideSpecularWeight = pbrmBool( vRmaos, "specular_weight_override", !samplable( m.rmaos ) )
		|| !samplable( m.rmaos ) || !alphaIsWeight;
	m.overridePorosity = pbrmBool( vRmaos, "porosity_override", false );
	m.porosity = pbrmNumber( vRmaos, "porosity", 0.5f );

	// Pattern B: primarySpecularColor carries the specular parameters in its
	// sparse `values`. ior / iorMax are read whether or not the slot is enabled;
	// the colour only when it is (a disabled slot is white).
	{
		QJsonObject vSpec;
		m.specularColor = pbrmSlot( uv, "primarySpecularColor", vSpec, m.diagnostics );
		{
			m.specularIor = qBound( 0.0f, pbrmNumber( vSpec, "specular_ior", 1.5f ), 1000.0f );
			m.specularIorMax = qBound( 0.0f, pbrmNumber( vSpec, "specular_ior_max", 4.25f ), 1000.0f );
			m.overrideSpecularColor = pbrmBool( vSpec, "specular_color_override", true );
			m.overrideSpecularIor = pbrmBool( vSpec, "specular_ior_override", true );
			if ( m.specularColor.enabled )
				pbrmColor( vSpec, "specular_color", m.specularTint );
			if ( m.specularColor.enabled ) {
				const bool hasMap = m.specularColor.pathValid;
				if ( hasMap && !m.overrideSpecularColor )
					m.features |= PbrmMaterial::SpecularColorTexture;
				if ( hasMap && !m.overrideSpecularIor )
					m.features |= PbrmMaterial::SpecularIorTexture;
				// overrideIor=false with no map: the editor preview packs the
				// constant as a texel over the ceiling, so it renders
				// min(ior, iorMax) (FO4CS PBRM.cpp:1002-1006).
				if ( !m.overrideSpecularIor && !hasMap )
					m.specularIor = qMin( m.specularIor, m.specularIorMax );
			}
		}
	}

	// Emission (lane PBRR4): OpenPBR emission_luminance in nits; 100 nits is linear 1.0
	// before exposure. With a map the
	// overrides default false: the map's RGB replaces the constant (ED:542-543).
	pbrmColor( vEmis, "emission_color", m.emissiveRGB );
	m.emissiveIntensity = qMax( 0.0f, pbrmNumber( vEmis, "emission_luminance", 0.0f ) ) / 100.0f;
	m.emissiveMask = qBound( 0.0f, pbrmNumber( vEmis, "emission_mask", 1.0f ), 1.0f );
	m.overrideEmissiveColor = pbrmBool( vEmis, "emission_color_override", !samplable( m.emissive ) ) || !samplable( m.emissive );
	m.overrideEmissiveMask = pbrmBool( vEmis, "emission_mask_override", !samplable( m.emissive ) ) || !samplable( m.emissive );

	// Tint masks (lane PBRR4, special layer 0 of the editor). The slot's enable is the
	// switch; a channel samples the map only with a valid path and its override off.
	{
		QJsonObject vTint;
		m.tintMask = pbrmSlot( uv, "primaryTintMask", vTint, m.diagnostics );
		m.tintEnabled = m.tintMask.enabled;
		static const char * const lc[4] = { "r", "g", "b", "a" };
		for ( int c = 0; c < 4; c++ ) {
			const QByteArray ov = QByteArray( "tint_mask_" ) + lc[c] + "_override";
			const bool over = pbrmBool( vTint, ov.constData(), true );
			m.tintUseTexture[c] = m.tintEnabled && samplable( m.tintMask ) && !over;
			m.tintMaskConst[c] = qBound( 0.0f, pbrmNumber( vTint, ( QByteArray( "tint_mask_" ) + lc[c] ).constData(), 0.0f ), 1.0f );
			pbrmColor( vTint, ( QByteArray( "tint_color_" ) + lc[c] ).constData(), m.tintColor[c] );
		}
		const QString ov = vTint.value( QStringLiteral( "tint_overlap" ) ).toString( QStringLiteral( "Normalize" ) );
		m.tintOverlap = ov == QLatin1StringView( "Add" ) ? 1 : ov == QLatin1StringView( "Priority RGBA" ) ? 2 : 0;
	}

	// Subsurface mask (primarySubsurface): _SSS map for foliage / Advanced Subsurface.
	{
		QJsonObject vSss;
		m.subsurface = pbrmSlot( uv, "primarySubsurface", vSss, m.diagnostics );
		m.subsurfaceWeight = qBound( 0.0f, pbrmNumber( vSss, "subsurface_weight", 1.0f ), 1.0f );
		m.overrideSubsurfaceWeight = pbrmBool( vSss, "subsurface_weight_override", !samplable( m.subsurface ) )
			|| !samplable( m.subsurface );
		pbrmColor( vSss, "subsurface_color", m.subsurfaceScatterTint );
		m.subsurfaceUseBaseColor = pbrmBool( vSss, "subsurface_use_base_color", false );
		m.subsurfaceBaseColorSaturation = qBound( 0.0f, pbrmNumber( vSss, "subsurface_base_color_saturation", 2.0f ), 4.0f );
		m.subsurfaceBaseColorBrightness = qBound( 0.0f, pbrmNumber( vSss, "subsurface_base_color_brightness", 1.0f ), 4.0f );
		if ( samplable( m.subsurface ) && !m.overrideSubsurfaceWeight )
			m.features |= PbrmMaterial::SubsurfaceTexture;

		/* lane IMPOSTORSSS3: OpenPBR thin-walled (notes/lodoptin1/thinwall_contract.md; the editor's load
		 * migration, wt-pbrmed-openpbr1 src/materialdocument.cpp ~1002-1065, is the reference). */
		const QJsonObject vParams = uv.value( QStringLiteral( "primarySubsurfaceParams" ) ).toObject();
		const bool paramsOn = vParams.value( QStringLiteral( "enabled" ) ).toBool( false );
		const QJsonObject pv = vParams.value( QStringLiteral( "values" ) ).toObject();
		m.subsurfaceAnisotropy = paramsOn
			? qBound( 0.0f, pbrmNumber( pv, "subsurface_scatter_anisotropy_norm", 0.5f ), 1.0f ) * 2.0f - 1.0f : 0.0f;
		/* Which files are thin-walled follows the runtime (FusionShaders wt-openpbr1 src/Materials/PBRM.cpp
		 * ~1599-1612): openPbr.geometry_thin_walled > root thinWalled (not renamed in v7) > not thin. A subsurface
		 * mode or shader name alone never makes a file thin. */
		bool hasThinKey = false, thinKey = false;
		if ( root.value( QStringLiteral( "thinWalled" ) ).isBool() ) {
			hasThinKey = true;
			thinKey = root.value( QStringLiteral( "thinWalled" ) ).toBool();
		}
		const QJsonValue gtw = root.value( QStringLiteral( "openPbr" ) ).toObject().value( QStringLiteral( "geometry_thin_walled" ) );
		if ( gtw.isBool() ) {
			hasThinKey = true;
			thinKey = gtw.toBool();
		}
		if ( hasThinKey ) {
			m.thinWalled = thinKey;
			m.thinWalledSource = thinKey ? 1 : 0;
		}
	}

	// Composition (lane PBRR4; FO4CS PBRM.cpp:654-664 + 747-757). Unknown mode names fall
	// back to the family default rather than refusing the binding.
	{
		const QJsonObject settings = root.value( QStringLiteral( "settings" ) ).toObject();
		const QJsonObject comp = settings.value( QStringLiteral( "Transparency/Composition" ) ).toObject();
		const QString mode = comp.value( QStringLiteral( "mode" ) ).toString().trimmed();
		static const char * const modes[8] = { "Opaque", "Alpha Test", "Alpha Blend", "Premultiplied",
			"Additive", "Multiply", "Physical Transmission", "Dedicated Water Pass" };
		m.composition = 0;
		for ( int k = 0; k < 8; k++ )
			if ( mode.compare( QLatin1StringView( modes[k] ), Qt::CaseInsensitive ) == 0 )
				m.composition = k;
		m.globalOpacity = qBound( 0.0f, pbrmNumber( comp, "alpha", 1.0f ), 1.0f );
		m.alphaThreshold = qBound( 0.0f, pbrmNumber( comp, "threshold", 0.5f ), 1.0f );
		m.alphaSourceConstant = comp.value( QStringLiteral( "alphaSource" ) ).toString()
			.compare( QLatin1StringView( "Constant" ), Qt::CaseInsensitive ) == 0;
		const QJsonObject depth = settings.value( QStringLiteral( "Transparency/Depth" ) ).toObject();
		m.depthWrite = pbrmBool( depth, "depthWrite", m.composition <= 1 );
		m.twoSided = pbrmBool( settings.value( QStringLiteral( "Shading/Core" ) ).toObject(), "twoSided", false );
	}

	// Derived feature mask (parser/cache bits, not the old BGSM CB2 sentinel).
	// The v6 specular-colour bits were set above.
	quint32 f = m.features;
	if ( samplable( m.baseColor ) ) {
		f |= PbrmMaterial::BaseColorTexture;
		if ( !m.overrideOpacity )
			f |= PbrmMaterial::OpacityTexture;
	}
	if ( samplable( m.normal ) ) {
		f |= PbrmMaterial::NormalTexture;
		if ( m.heightInBlue )
			f |= PbrmMaterial::NormalHeightBlue;
		if ( m.curvatureInAlpha )
			f |= PbrmMaterial::NormalCurvature;
	}
	if ( samplable( m.rmaos ) ) {
		f |= PbrmMaterial::RmaosTexture;
		if ( !m.overrideRoughness )
			f |= PbrmMaterial::RmaosRoughness;
		if ( !m.overrideMetallic )
			f |= PbrmMaterial::RmaosMetallic;
		if ( !m.overrideAo )
			f |= PbrmMaterial::RmaosAo;
		if ( !m.overrideSpecularWeight )
			f |= PbrmMaterial::RmaosSpecularWeight;
		if ( alphaIsPorosity )
			f |= PbrmMaterial::RmaosPorosity;
	}
	// the map is SAMPLED only when a channel is not overridden (FO4CS PBRM.cpp:896-897);
	// an unsampled map must not abort the binding when it fails to load
	if ( samplable( m.emissive ) && ( !m.overrideEmissiveColor || !m.overrideEmissiveMask ) )
		f |= PbrmMaterial::EmissiveTexture;
	m.features = f;

	m.ok = !m.unsupported;
	return m;
}


float pbrmIorF0( float ior )
{
	const float eta = ior > 0.0f ? ior : 0.0f;
	const float r = ( eta - 1.0f ) / ( eta + 1.0f );
	return r * r;
}


float pbrmDielectricF0( const PbrmMaterial & m )
{
	return qMin( m.specularWeight * pbrmIorF0( m.specularIor ), 1.0f );
}


PbrmMaterial pbrmParseFile( const QString & path )
{
	PbrmMaterial m;
	QFile f( path );
	if ( !f.open( QIODevice::ReadOnly ) ) {
		m.error = QStringLiteral( "cannot open \"%1\": %2" ).arg( path, f.errorString() );
		return m;
	}
	if ( f.size() > PBRM_MAX_PAYLOAD + 12 ) {
		m.error = QStringLiteral( "file larger than a PBRM envelope can be" );
		return m;
	}
	return pbrmParse( f.readAll() );
}


bool pbrmWriteV7( const QString & outPath, const PbrmV7WriteDesc & desc, bool * outValid )
{
	if ( outValid ) *outValid = false;

	QJsonArray textures;
	auto addTex = [&]( const QString & path ) -> int {
		if ( path.isEmpty() ) return -1;
		for ( int i = 0; i < textures.size(); i++ )
			if ( textures.at( i ).toString().compare( path, Qt::CaseInsensitive ) == 0 )
				return i;
		const int idx = textures.size();
		textures.append( path );
		return idx;
	};
	auto makeBind = []( int texIdx, const char * swz, bool srgb = false ) {
		QJsonObject o;
		o.insert( QStringLiteral( "tex" ), texIdx );
		o.insert( QStringLiteral( "swizzle" ), QString::fromLatin1( swz ) );
		if ( srgb )
			o.insert( QStringLiteral( "srgb" ), true );
		return o;
	};

	const int idxBase = addTex( desc.texBase );
	const int idxNorm = addTex( desc.texNorm );
	const int idxRmaos = addTex( desc.texRmaos );
	const int idxEmis = addTex( desc.texEmis );

	QJsonObject inputs;
	if ( idxBase >= 0 )
		inputs.insert( QStringLiteral( "base_color" ), makeBind( idxBase, "rgb", true ) );
	else
		inputs.insert( QStringLiteral( "base_color" ), QJsonArray{ 1.0, 1.0, 1.0 } );

	if ( desc.alphaTested && idxBase >= 0 )
		inputs.insert( QStringLiteral( "geometry_opacity" ), makeBind( idxBase, "a" ) );
	else
		inputs.insert( QStringLiteral( "geometry_opacity" ), 1.0 );

	if ( idxNorm >= 0 )
		inputs.insert( QStringLiteral( "geometry_normal" ), makeBind( idxNorm, "rgb" ) );
	inputs.insert( QStringLiteral( "geometry_normal_strength" ), 1.0 );

	if ( idxRmaos >= 0 ) {
		inputs.insert( QStringLiteral( "specular_roughness" ), makeBind( idxRmaos, "r" ) );
		inputs.insert( QStringLiteral( "base_metalness" ), makeBind( idxRmaos, "g" ) );
		inputs.insert( QStringLiteral( "ambient_occlusion" ), makeBind( idxRmaos, "b" ) );
		if ( desc.overrideSpecularWeight )
			inputs.insert( QStringLiteral( "specular_weight" ), double( desc.specularWeight ) );
		else
			inputs.insert( QStringLiteral( "specular_weight" ), makeBind( idxRmaos, "a" ) );
	} else {
		inputs.insert( QStringLiteral( "specular_roughness" ), double( desc.fallbackRoughness ) );
		inputs.insert( QStringLiteral( "base_metalness" ), 0.0 );
		inputs.insert( QStringLiteral( "ambient_occlusion" ), 1.0 );
		inputs.insert( QStringLiteral( "specular_weight" ), double( desc.specularWeight ) );
	}

	if ( idxEmis >= 0 ) {
		inputs.insert( QStringLiteral( "emission_color" ), makeBind( idxEmis, "rgb", true ) );
		inputs.insert( QStringLiteral( "emission_luminance" ), double( desc.emissionLuminance ) );
	} else {
		inputs.insert( QStringLiteral( "emission_luminance" ), 0.0 );
	}

	QJsonObject root;
	root.insert( QStringLiteral( "schema" ), QStringLiteral( "FO4.PBRM.Material" ) );
	root.insert( QStringLiteral( "schemaVersion" ), 7 );
	root.insert( QStringLiteral( "shader" ), QStringLiteral( "Standard" ) );
	root.insert( QStringLiteral( "hlodBentNormalInNormalBA" ), desc.hlodBentNormalInNormalBA && idxNorm >= 0 );
	if ( !desc.texSkyVis.isEmpty() )
		root.insert( QStringLiteral( "hlodSkyVisPath" ), desc.texSkyVis );
	root.insert( QStringLiteral( "textures" ), textures );
	root.insert( QStringLiteral( "inputs" ), inputs );
	if ( desc.alphaTested ) {
		QJsonObject comp;
		comp.insert( QStringLiteral( "mode" ), QStringLiteral( "Alpha Test" ) );
		comp.insert( QStringLiteral( "threshold" ), double( desc.alphaThreshold ) );
		QJsonObject settings;
		settings.insert( QStringLiteral( "Transparency/Composition" ), comp );
		root.insert( QStringLiteral( "settings" ), settings );
	}

	const QByteArray json = QJsonDocument( root ).toJson( QJsonDocument::Compact );
	QByteArray bytes;
	bytes.reserve( 12 + json.size() );
	bytes.append( "PBRM", 4 );
	const quint32 ver = 7U;
	const quint32 len = quint32( json.size() );
	char hdr[8];
	hdr[0] = char( ver & 0xFF ); hdr[1] = char( ( ver >> 8 ) & 0xFF );
	hdr[2] = char( ( ver >> 16 ) & 0xFF ); hdr[3] = char( ( ver >> 24 ) & 0xFF );
	hdr[4] = char( len & 0xFF ); hdr[5] = char( ( len >> 8 ) & 0xFF );
	hdr[6] = char( ( len >> 16 ) & 0xFF ); hdr[7] = char( ( len >> 24 ) & 0xFF );
	bytes.append( hdr, 8 );
	bytes.append( json );

	const PbrmMaterial check = pbrmParse( bytes );
	const bool valid = check.ok && !check.unsupported && check.isV7;
	if ( outValid ) *outValid = valid;
	if ( !valid )
		return false;

	const QFileInfo fi( outPath );
	QDir().mkpath( fi.absolutePath() );
	QFile f( outPath );
	if ( !f.open( QIODevice::WriteOnly ) )
		return false;
	return f.write( bytes ) == bytes.size();
}
