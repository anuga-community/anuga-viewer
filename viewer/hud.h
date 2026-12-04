
/*
    Head's up viewer class

    An OpenSceneGraph viewer for ANUGA .sww files.
    Copyright (C) 2004, 2009 Geoscience Australia
*/


#ifndef HUD_H
#define HUD_H

#include <project.h>
#include <osg/Projection>
#include <osgText/Font>
#include <osgText/Text>
#include <osgViewer/Viewer>
#include "linegraph.h"

// A resolution-independent canvas for our HUD layout
#define ORTHO2D_WIDTH 1280
#define ORTHO2D_HEIGHT 1024

/**
 * The orthographically projected heads up display.
 */
class HeadsUpDisplay
{

public:

	enum HudVisibility { HUD_FULL, HUD_MINIMAL, HUD_NONE };

    HeadsUpDisplay();
	/**
	 * Set the time display.
	*/
	virtual void setTime(float t);

	/**
	 * Set the application's title.
	 */
    	virtual void setTitle(const std::string & s);

	/**
	 * Set the status text of a field.
	 */
		virtual void setStatus(const std::string & aField, const std::string & aStatus);

		/** Show/hide the colour bar (grid mode). It stays hidden while no colour scale applies. */
		virtual void setShowIntensityScale(bool aSet)	{ _scaleRequested = aSet; applyIntensityScaleVisibility(); }

		/**
		 * Describe the colour scale currently applied to the water, so the
		 * colour bar can label itself.
		 * @param aTitle  quantity name, e.g. "max depth"
		 * @param aUnit   unit, e.g. "m/s"
		 * @param aMin    value drawn at the blue (bottom) end
		 * @param aMax    value drawn at the red (top) end
		 * @param aApplicable false when the water is not coloured by a scale
		 *                    (flat blue mode); the bar is then hidden.
		 */
		virtual void setIntensityScale(const std::string & aTitle, const std::string & aUnit,
		                               float aMin, float aMax, bool aApplicable = true);

		/** Cycle through Full → Minimal (title+time only) → None → Full */
		virtual void cycleVisibility();

		/** Toggle the key-bindings help panel on/off */
		virtual void toggleHelp();

		/** Legacy toggle used by recording/playback state: true=FULL, false=NONE */
		virtual void setVisible(bool aVisible);
		virtual bool isVisible() { return _hudVisibility != HUD_NONE; }

	/**
	 * Tick the hud
	 */
    	virtual void update();

	/**
	 * Get the hud's projection for rendering.
	 */
    	virtual osg::Projection* get(){ return _projection; }

		/**
		 * Set time series data.
		 * @param aData 1D timeseries array.
		 */
		void setTimeSeriesData(osg::ref_ptr<osg::FloatArray> aData, float aTimeLength, std::string aTitle, std::string aUnit = "m");

		/**
		 * Show a profile graph (levels against distance along a line) in the
		 * graph panel, replacing any time series.  An empty aX clears it.
		 */
		void setProfileData(const std::string& aTitle, const std::vector<float>& aX,
		                    const std::vector<LineGraph::Series>& aSeries, float aYMin, float aYMax,
		                    int aFillTop, int aFillBase);

protected:
	/**
	 * Add a text button to the HUD.
	 * Its data may be changed on-the-fly.
	 * @param aPos Screen position
	 * @param aFont Font to use
	 * @param aLarge true if large font size is to be used
	 * @param rightAlign if true, text is right-aligned at aPos
	 */
	osgText::Text * addText(const osg::Vec3 & aPos, osgText::Font & aFont,
	                        bool aLarge = false, bool rightAlign = false);

	/**
	 * Add a status line at an explicit canvas position.
	 * @param aLabel  key used with setStatus()
	 * @param aParentGeode  geode to attach the drawable to
	 * @param aPos    position in ORTHO2D canvas coords
	 * @param rightAlign  if true, text is right-aligned at aPos
	 */
	void addStatusLine(const std::string & aKey, const std::string & aDisplayLabel,
	                   osg::Geode* aParentGeode,
	                   const osg::Vec3& aPos, bool rightAlign = false);

	void applyVisibility();
	void applyIntensityScaleVisibility();

protected:

	// @todo refactor this into linegraph, pass as parameter
	struct TimeseriesGraphData
	{
		osg::ref_ptr<osg::FloatArray> _data;
		float _timelength;
		std::string _title;
		std::string _unit;
		// a profile instead of a time series, when _profileX is not empty
		std::vector<float> _profileX;
		std::vector<LineGraph::Series> _profileSeries;
		float _profileYMin, _profileYMax;
		int _profileFillTop, _profileFillBase;
	};

	struct StatusData
	{
		std::string _displayLabel;  /**< prefix shown in HUD, e.g. "color (v/V)" */
		std::string _label;
		osgText::Text * _drawable;
	};

	typedef std::map<std::string, StatusData> TStatusMap;
	typedef std::pair<std::string, StatusData> TStatusPair;


	TimeseriesGraphData _graphdata;
	class LineGraph * _linegraph;

    osg::Projection* _projection;
	osg::Switch * _intensity_scale_switch;
	osgText::Text * _scaleTitleText;	/**< quantity + unit, above the colour bar */
	osgText::Text * _scaleMaxText;		/**< top (red) end */
	osgText::Text * _scaleMidText;		/**< midpoint */
	osgText::Text * _scaleMinText;		/**< bottom (blue) end */
	std::string _scaleTitle, _scaleUnit;
	float _scaleMin, _scaleMax;
	bool _scaleRequested;	/**< grid mode asks for the colour bar */
	bool _scaleApplicable;	/**< current colour mode uses the colour ramp */
	bool _dirtyscale;
	osg::Switch * _text_switch;    /**< Switch for title + time (shown in MINIMAL and FULL) */
	osg::Switch * _status_switch;  /**< Switch for status lines (shown in FULL only) */
	osg::Switch * _help_switch;   /**< Switch for help panel (toggled by h key) */
	bool          _helpVisible;
    osgText::Text* _titletext;
    osgText::Text* _timetext;
    float _timevalue;
	TStatusMap _statusmap;
    std::string _titlestring;
    bool _dirtytime, _dirtystatus, _dirtytitle, _dirtytimeseries;
    virtual ~HeadsUpDisplay();

	osg::MatrixTransform* _xfm;

	osgText::Font* _font;

	HudVisibility _hudVisibility;
	bool _visibility_dirty;

};

#endif  // HUD_H
