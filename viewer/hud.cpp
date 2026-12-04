
/*
  HeadsUpDisplay class for orthographic foreground display of text

  An OpenSceneGraph viewer for ANUGA .sww files.
  Copyright (C) 2004, 2009 Geoscience Australia
*/

#include <iostream>
#include <stdio.h>
#include <sstream>
#include <osg/Geode>
#include <osg/Geometry>
#include <osg/Group>
#include <osg/MatrixTransform>
#include <osg/StateSet>
#include <osgViewer/Viewer>

#include "linegraph.h"
#include "project.h"
#include "hud.h"

#define DEF_HUD_COLOUR   0.8, 0.8, 0.8, 1.0
osg::Vec4 COLORBAR_TEXT_COL(0.8, 0.8, 0.8, 1.0);


// The graph panel (time series, hydrograph, section): its top kept below the
// last status line (TSY - 12*DY in anugahud.cpp), its bottom above the filename.
static const float GRAPH_Y = 410.0f;
static const float GRAPH_H = 330.0f;

// constructor
HeadsUpDisplay::HeadsUpDisplay()
	: _linegraph(NULL),
	_scaleMin(0.0f),
	_scaleMax(1.0f),
	_scaleRequested(false),
	_scaleApplicable(false),
	_dirtyscale(false),
	_font(NULL),
	_hudVisibility(HUD_FULL),
	_visibility_dirty(false),
	_helpVisible(false)
{
   // a heads-up display requires an orthographic projection
   _projection = new osg::Projection;
   _projection->setMatrix( osg::Matrix::ortho2D(0,ORTHO2D_WIDTH,0,ORTHO2D_HEIGHT) );

   // font
   std::string SWOLLEN_BINDIR;
   std::string FONT_PATH;
   char *ptr = getenv( "SWOLLEN_BINDIR" );

   if (ptr)
      SWOLLEN_BINDIR = std::string(ptr);
   else
      SWOLLEN_BINDIR = std::string( "." );

   FONT_PATH = SWOLLEN_BINDIR + std::string( "/fonts/arial.ttf" );
   std::cout << "FONT_PATH = " << FONT_PATH << std::endl;

   _font = osgText::readFontFile(FONT_PATH);

   // title text (top-left) — offset enough below canvas edge for ascenders
   _titletext = addText(osg::Vec3(20, ORTHO2D_HEIGHT-40, 0), *_font);
   _dirtytime = false;

   // timer text (top-right, right-aligned, large) — same baseline
   _timetext = addText(osg::Vec3(ORTHO2D_WIDTH-20, ORTHO2D_HEIGHT-40, 0), *_font, true, true);
   _timevalue = 0.0;
   _dirtytime = true;

   _dirtytimeseries = false;

   // state
   osg::StateSet *state = _projection->getOrCreateStateSet();
   state->setRenderBinDetails(100, "RenderBin");   // above every overlay in the scene (flow 20-21, hydrograph and section lines 22-23)
   state->setMode(GL_DEPTH_TEST,osg::StateAttribute::OFF);
   state->setMode( GL_LIGHTING, osg::StateAttribute::OFF );

   // scenegraph
   _xfm = new osg::MatrixTransform;
   _xfm->setReferenceFrame(osg::Transform::ABSOLUTE_RF);
   _xfm->setMatrix(osg::Matrix::identity());

   // title + time: shown in FULL and MINIMAL
   osg::Geode* textnode = new osg::Geode;
   textnode->addDrawable( _titletext );
   textnode->addDrawable( _timetext );
   _text_switch = new osg::Switch;
   _text_switch->addChild(textnode);
   _text_switch->setAllChildrenOn();

   // status lines: shown in FULL only (populated by AnugaHUD)
   _status_switch = new osg::Switch;
   _status_switch->setAllChildrenOn();

   osg::Geode* intensity_scale_node = new osg::Geode;
   _intensity_scale_switch = new osg::Switch;

   // Colour bar: 16 x 256 at (30,300) running down to y=44. Labels sit to the
   // right, vertically centred on the top, middle and bottom of the bar; the
   // text is filled in by setIntensityScale() to follow the live colour range.
   const float BAR_X = 30.0f, BAR_TOP = 300.0f, BAR_H = 256.0f, LABEL_X = 54.0f;

   _scaleTitleText = addText(osg::Vec3(BAR_X, BAR_TOP + 14, 0), *_font);
   _scaleMaxText   = addText(osg::Vec3(LABEL_X, BAR_TOP, 0), *_font);
   _scaleMidText   = addText(osg::Vec3(LABEL_X, BAR_TOP - BAR_H/2, 0), *_font);
   _scaleMinText   = addText(osg::Vec3(LABEL_X, BAR_TOP - BAR_H, 0), *_font);

   osgText::Text* scaletexts[] = { _scaleTitleText, _scaleMaxText, _scaleMidText, _scaleMinText };
   for (int i = 0; i < 4; i++)
   {
		scaletexts[i]->setColor(COLORBAR_TEXT_COL);
		if (i > 0) scaletexts[i]->setAlignment(osgText::Text::LEFT_CENTER);
		intensity_scale_node->addDrawable(scaletexts[i]);
   }
	intensity_scale_node->addDrawable(IntensityBar_Create(osg::Vec3(BAR_X,BAR_TOP,0), 16, BAR_H));
	_intensity_scale_switch->addChild(intensity_scale_node);
   _intensity_scale_switch->setAllChildrenOff();

   _help_switch = new osg::Switch;
   _help_switch->setAllChildrenOff();

   _xfm->addChild( _text_switch );
   _xfm->addChild( _status_switch );
   _xfm->addChild( _intensity_scale_switch );
   _xfm->addChild( _help_switch );
   _projection->addChild( _xfm );
}


HeadsUpDisplay::~HeadsUpDisplay()
{
	if (_linegraph)
	{
		delete _linegraph;
		_linegraph = NULL;
	}
}


osgText::Text * HeadsUpDisplay::addText(const osg::Vec3 & aPos, osgText::Font & aFont,
                                        bool aLarge, bool rightAlign)
{
	osgText::Text * text = new osgText::Text;

	text->setFont(&aFont);
	text->setColor(osg::Vec4(DEF_HUD_COLOUR));
	text->setCharacterSize(aLarge ? 30 : 20);
	text->setPosition(aPos);
	text->setFontResolution(40, 40);
	text->setDataVariance(osg::Object::DYNAMIC);
	if (rightAlign)
		text->setAlignment(osgText::Text::RIGHT_BASE_LINE);

	return text;
}


void HeadsUpDisplay::setTime( float t )
{
   if( t != _timevalue )
   {
      _timevalue = t;
      _dirtytime = true;
   }
}


void HeadsUpDisplay::setTitle( const std::string & s )
{
   if( s != _titlestring )
   {
      _titlestring = s;
      _dirtytitle = true;
   }
}


void HeadsUpDisplay::setStatus(const std::string & aField, const std::string & aStatus)
{
	_statusmap[aField]._label = aStatus;
    _dirtystatus = true;
}


void HeadsUpDisplay::setIntensityScale(const std::string & aTitle, const std::string & aUnit,
                                       float aMin, float aMax, bool aApplicable)
{
	if (aApplicable != _scaleApplicable)
	{
		_scaleApplicable = aApplicable;
		applyIntensityScaleVisibility();
	}

	if (aTitle != _scaleTitle || aUnit != _scaleUnit || aMin != _scaleMin || aMax != _scaleMax)
	{
		_scaleTitle = aTitle;
		_scaleUnit = aUnit;
		_scaleMin = aMin;
		_scaleMax = aMax;
		_dirtyscale = true;
	}
}


void HeadsUpDisplay::applyIntensityScaleVisibility()
{
	if (_scaleRequested && _scaleApplicable)
		_intensity_scale_switch->setAllChildrenOn();
	else
		_intensity_scale_switch->setAllChildrenOff();
}


void HeadsUpDisplay::toggleHelp()
{
	_helpVisible = !_helpVisible;
	if (_helpVisible)
		_help_switch->setAllChildrenOn();
	else
		_help_switch->setAllChildrenOff();
}


void HeadsUpDisplay::cycleVisibility()
{
	switch (_hudVisibility)
	{
		case HUD_FULL:    _hudVisibility = HUD_MINIMAL; break;
		case HUD_MINIMAL: _hudVisibility = HUD_NONE;    break;
		case HUD_NONE:    _hudVisibility = HUD_FULL;    break;
	}
	_visibility_dirty = true;
}


void HeadsUpDisplay::setVisible(bool aVisible)
{
	HudVisibility v = aVisible ? HUD_FULL : HUD_NONE;
	if (v != _hudVisibility)
	{
		_hudVisibility = v;
		_visibility_dirty = true;
	}
}


void HeadsUpDisplay::applyVisibility()
{
	switch (_hudVisibility)
	{
		case HUD_FULL:
			_text_switch->setAllChildrenOn();
			_status_switch->setAllChildrenOn();
			break;
		case HUD_MINIMAL:
			_text_switch->setAllChildrenOn();
			_status_switch->setAllChildrenOff();
			break;
		case HUD_NONE:
			_text_switch->setAllChildrenOff();
			_status_switch->setAllChildrenOff();
			break;
	}
}


void HeadsUpDisplay::update()
{
   if( _dirtytime )
   {
      char timestr[256];
      sprintf(timestr, "t = %-7.2f", _timevalue);
      _timetext->setText(timestr);
      _dirtytime = false;
   }


   if( _dirtystatus )
   {
		for(TStatusMap::iterator i = _statusmap.begin(); i!=_statusmap.end(); ++i)
		{
			std::ostringstream text;
			text << i->second._displayLabel << ": " << i->second._label;
			i->second._drawable->setText(text.str());
		}
      _dirtystatus = false;
   }


   if( _dirtyscale )
   {
		char buf[64];
		_scaleTitleText->setText(_scaleTitle + " (" + _scaleUnit + ")");
		snprintf(buf, sizeof(buf), "%g", _scaleMax);
		_scaleMaxText->setText(buf);
		snprintf(buf, sizeof(buf), "%g", 0.5f * (_scaleMin + _scaleMax));
		_scaleMidText->setText(buf);
		snprintf(buf, sizeof(buf), "%g", _scaleMin);
		_scaleMinText->setText(buf);
		_dirtyscale = false;
   }


   if( _dirtytitle )
   {
      _titletext->setText(_titlestring);
      _dirtytitle = false;
   }

   if (_dirtytimeseries)
   {
		if (_linegraph)
		{
			_xfm->removeChild(_linegraph->getGeode());
			delete(_linegraph);
			_linegraph = NULL;
		}

		osg::FloatArray * fa = _graphdata._data.get();
		if (_graphdata._profileX.size() > 1)
		{
			_linegraph = new LineGraph;
			_xfm->addChild(_linegraph->setUpProfile(_graphdata._title, _graphdata._profileX, _graphdata._profileSeries,
				_graphdata._profileYMin, _graphdata._profileYMax, _graphdata._profileFillTop, _graphdata._profileFillBase,
				osg::Vec3(16.0f, GRAPH_Y, 0), osg::Vec2(ORTHO2D_WIDTH - 400, GRAPH_H)));
		}
		else if (fa && fa->size()>1)
		{
			_linegraph = new LineGraph;
			_xfm->addChild(_linegraph->setUpScene(_graphdata._title, _graphdata._unit, fa, _graphdata._timelength, osg::Vec3(16.0f, GRAPH_Y, 0), osg::Vec2(ORTHO2D_WIDTH - 400, GRAPH_H)));
		}

		_dirtytimeseries = false;
   }

	if (_visibility_dirty)
	{
		_visibility_dirty = false;
		applyVisibility();
	}
}

void HeadsUpDisplay::setTimeSeriesData(osg::ref_ptr<osg::FloatArray> aData, float aTimeLength, std::string aTitle, std::string aUnit)
{
	_dirtytimeseries = true;
	_graphdata._data = aData;
	_graphdata._timelength = aTimeLength;
	_graphdata._title = aTitle;
	_graphdata._unit = aUnit;
	_graphdata._profileX.clear();
	_graphdata._profileSeries.clear();
}

void HeadsUpDisplay::setProfileData(const std::string& aTitle, const std::vector<float>& aX,
                                    const std::vector<LineGraph::Series>& aSeries, float aYMin, float aYMax,
                                    int aFillTop, int aFillBase)
{
	_dirtytimeseries = true;
	_graphdata._data = NULL;
	_graphdata._title = aTitle;
	_graphdata._profileX = aX;
	_graphdata._profileSeries = aSeries;
	_graphdata._profileYMin = aYMin;
	_graphdata._profileYMax = aYMax;
	_graphdata._profileFillTop = aFillTop;
	_graphdata._profileFillBase = aFillBase;
}


void HeadsUpDisplay::addStatusLine(const std::string & aKey, const std::string & aDisplayLabel,
                                   osg::Geode* aParentGeode,
                                   const osg::Vec3& aPos, bool rightAlign)
{
	StatusData data;
	data._displayLabel = aDisplayLabel;
	data._drawable = addText(aPos, *_font, false, rightAlign);
	_statusmap.insert(TStatusPair(aKey, data));
	aParentGeode->addDrawable( data._drawable );
	_dirtystatus = true;
}
