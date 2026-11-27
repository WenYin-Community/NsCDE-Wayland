/*
 * Verbatim copies of FvwmButtons.c helpers needed by the ported
 * rendering path (LoadIconFile, RecursiveLoadData).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libs/fvwmlib.h"
#include "libs/ColorUtils.h"
#include "FvwmButtons.h"
#include "draw.h"

int LoadIconFile(const char *s, FvwmPicture **p, int cset)
{
	FvwmPictureAttributes fpa;

	fpa.mask = 0;
	if (cset >= 0 && Colorset[cset].do_dither_icon)
	{
		fpa.mask |= FPAM_DITHER;
	}
	if (UberButton->c->flags.b_TransBack)
	{
		fpa.mask |= FPAM_NO_ALPHA;
	}
	*p = PCacheFvwmPicture(Dpy, MyWindow, imagePath, s, fpa);
	if (*p)
	{
		return 1;
	}
	return 0;
}

/**
*** RecursiveLoadData()
*** Loads colors, fonts and icons, and calculates buttonsizes
**/
void RecursiveLoadData(button_info *b, int *maxx, int *maxy)
{
  int i, x = 0, y = 0, ix, iy, tx, ty, hix, hiy, htx, hty, pix, piy, ptx, pty;
  FlocaleFont *Ffont;

  if (!b)
    return;

#ifdef DEBUG_LOADDATA
  fvwm_debug(MyName, "%s: Loading: Button 0x%06x: colors", __func__,
             (ushort)b);
#endif


  /* initialise button colours and background */
  if (b->flags.b_Colorset)
  {
    int cset = b->colorset;

    /* override normal icon options */
    if (b->flags.b_IconBack && !b->flags.b_TransBack)
    {
      free(b->back);
    }
    b->flags.b_IconBack = 0;
    b->flags.b_TransBack = 0;

    /* fetch the colours from the colorset */
    b->fc = Colorset[cset].fg;
    b->bc = Colorset[cset].bg;
    b->hc = Colorset[cset].hilite;
    b->sc = Colorset[cset].shadow;
    if (Colorset[cset].pixmap != None)
    {
      /* we have a pixmap */
      b->backicon = NULL;
      b->flags.b_IconBack = 1;
    }
  }
  else /* no colorset */
  {
    b->colorset = -1;
    if (b->flags.b_Fore)
      b->fc = GetColor(b->fore);
    if (b->flags.b_Back)
    {
      b->bc = GetColor(b->back);
      b->hc = GetHilite(b->bc);
      b->sc = GetShadow(b->bc);
      if (b->flags.b_IconBack)
      {
	if (!LoadIconFile(b->back, &b->backicon, b->colorset))
	  b->flags.b_Back = 0;
      }
    } /* b_Back */
  } /* !b_Colorset */

  /* initialise container colours and background */
  if (b->flags.b_Container)
  {
    if (b->c->flags.b_Colorset)
    {
      int cset = b->c->colorset;

      /* override normal icon options */
      if (b->c->flags.b_IconBack && !b->c->flags.b_TransBack)
      {
	free(b->c->back_file);
      }
      b->c->flags.b_IconBack = 0;
      b->c->flags.b_TransBack = 0;

      /* fetch the colours from the colorset */
      b->c->fc = Colorset[cset].fg;
      b->c->bc = Colorset[cset].bg;
      b->c->hc = Colorset[cset].hilite;
      b->c->sc = Colorset[cset].shadow;
      if (Colorset[cset].pixmap != None)
      {
	/* we have a pixmap */
	b->c->backicon = NULL;
	b->c->flags.b_IconBack = 1;
      }
    }
    else /* no colorset */
    {
       b->c->colorset = -1;
#ifdef DEBUG_LOADDATA
      fvwm_debug(MyName, ", colors2");
#endif
      if (b->c->flags.b_Fore)
	b->c->fc = GetColor(b->c->fore);
      if (b->c->flags.b_Back)
      {
	b->c->bc = GetColor(b->c->back);
	b->c->hc = GetHilite(b->c->bc);
	b->c->sc = GetShadow(b->c->bc);
	if (b->c->flags.b_IconBack && !b->c->flags.b_TransBack)
	{
	  if (!LoadIconFile(b->c->back_file, &b->c->backicon, -1))
	    b->c->flags.b_IconBack = 0;
	}
      }
    } /* !b_Colorset */
  } /* b_Container */



  /* Load the font */
  if (b->flags.b_Font)
  {
#ifdef DEBUG_LOADDATA
    fvwm_debug(MyName, ", font \"%s\"", b->font_string);
#endif

    if (strncasecmp(b->font_string, "none", 4) == 0)
    {
      b->Ffont = NULL;
    }
    else if (!(b->Ffont = FlocaleLoadFont(Dpy, b->font_string, MyName)))
    {
      b->flags.b_Font = 0;
    }
  }

  if (b->flags.b_Container && b->c->flags.b_Font)
  {
#ifdef DEBUG_LOADDATA
    fvwm_debug(MyName, ", font2 \"%s\"", b->c->font_string);
#endif
    if (strncasecmp(b->c->font_string, "none", 4) == 0)
    {
      b->c->Ffont = NULL;
    }
    else if (!(b->c->Ffont = FlocaleLoadFont(Dpy, b->c->font_string, MyName)))
    {
      b->c->flags.b_Font = 0;
    }
  }

  /* Calculate subbutton sizes */
  if (b->flags.b_Container && b->c->num_buttons)
  {
#ifdef DEBUG_LOADDATA
    fvwm_debug(MyName, ", entering container\n");
#endif
    for (i = 0; i < b->c->num_buttons; i++)
      if (b->c->buttons[i])
	RecursiveLoadData(b->c->buttons[i], &x, &y);

    if (b->c->flags.b_Size)
    {
      x = b->c->minx;
      y = b->c->miny;
    }
#ifdef DEBUG_LOADDATA
    fvwm_debug(MyName, "%s: Loading: Back to container 0x%06x", __func__,
               (ushort)b);
#endif

    x *= b->c->num_columns;
    y *= b->c->num_rows;
    b->c->width = x;
    b->c->height = y;
  }

  /* $ix & $iy are dimensions of Icon
     $tx & $ty are dimensions of Title
     $hix & $hiy are dimensions of ActiveIcon
     $htx & $hty are dimensions of ActiveTitle
     $pix & $piy are dimensions of PressIcon
     $ptx & $pty are dimensions of PressTitle

     Note that if No ActiveIcon is specified, Icon is displayed during hover.
     Similarly for ActiveTitle, PressIcon & PressTitle. */
  ix = iy = tx = ty = hix = hiy = htx = hty = pix = piy = ptx = pty = 0;

  /* Load the icon */
  if (
	  b->flags.b_Icon &&
	  LoadIconFile(b->icon_file, &b->icon, buttonColorset(b)))
  {
#ifdef DEBUG_LOADDATA
    fvwm_debug(MyName, ", icon \"%s\"", b->icon_file);
#endif
    ix = b->icon->width;
    iy = b->icon->height;
  }
  else
    b->flags.b_Icon = 0;

  /* load the active icon. */
  if (b->flags.b_ActiveIcon &&
      LoadIconFile(b->active_icon_file, &b->activeicon, buttonColorset(b)))
  {
#ifdef DEBUG_LOADDATA
    fvwm_debug(MyName, ", active icon \"%s\"", b->active_icon_file);
#endif

    hix = b->activeicon->width;
    hiy = b->activeicon->height;
  }
  else
  {
    hix = ix;
    hiy = iy;
    b->flags.b_ActiveIcon = 0;
  }

  /* load the press icon. */
  if (b->flags.b_PressIcon &&
      LoadIconFile(b->press_icon_file, &b->pressicon, buttonColorset(b)))
  {
#ifdef DEBUG_LOADDATA
    fvwm_debug(MyName, ", press icon \"%s\"", b->press_icon_file);
#endif

    pix = b->pressicon->width;
    piy = b->pressicon->height;
  }
  else
  {
    pix = ix;
    piy = iy;
    b->flags.b_PressIcon = 0;
  }

  /* calculate Title dimensions. */
  if (b->flags.b_Title && (Ffont = buttonFont(b)))
  {
#ifdef DEBUG_LOADDATA
    fvwm_debug(MyName, ", title \"%s\"", b->title);
#endif
    if (buttonJustify(b)&b_Horizontal)
    {
      tx = buttonXPad(b) + FlocaleTextWidth(Ffont, b->title, strlen(b->title));
      ty = Ffont->height;
    }
    else
    {
      tx = FlocaleTextWidth(Ffont, b->title, strlen(b->title));
      ty = Ffont->height;
    }
  }

  /* calculate ActiveTitle dimensions. */
  if (b->flags.b_ActiveTitle && (Ffont = buttonFont(b)))
  {
#ifdef DEBUG_LOADDATA
    fvwm_debug(MyName, ", title \"%s\"", b->title);
#endif
    if (buttonJustify(b) & b_Horizontal)
    {
      htx = buttonXPad(b) + FlocaleTextWidth(Ffont, b->activeTitle,
	      strlen(b->activeTitle));
      hty = Ffont->height;
    }
    else
    {
      htx = FlocaleTextWidth(Ffont, b->activeTitle, strlen(b->activeTitle));
      hty = Ffont->height;
    }
  }
  else
  {
    htx = tx;
    hty = ty;
  }

  /* calculate PressTitle dimensions. */
  if (b->flags.b_PressTitle && (Ffont = buttonFont(b)))
  {
#ifdef DEBUG_LOADDATA
    fvwm_debug(MyName, ", title \"%s\"", b->title);
#endif
    if (buttonJustify(b) & b_Horizontal)
    {
      ptx = buttonXPad(b) + FlocaleTextWidth(Ffont, b->pressTitle,
	      strlen(b->pressTitle));
      pty = Ffont->height;
    }
    else
    {
      ptx = FlocaleTextWidth(Ffont, b->pressTitle, strlen(b->pressTitle));
      pty = Ffont->height;
    }
  }
  else
  {
    ptx = tx;
    pty = ty;
  }

  x += max(max(ix, tx), max(hix, htx));
  y += max(iy + ty, hiy + hty);

  if (b->flags.b_Size)
  {
    x = b->minx;
    y = b->miny;
  }

  x += 2 * (buttonFrame(b) + buttonXPad(b));
  y += 2 * (buttonFrame(b) + buttonYPad(b));

  x /= b->BWidth;
  y /= b->BHeight;

  *maxx = max(x, *maxx);
  *maxy = max(y, *maxy);
#ifdef DEBUG_LOADDATA
  fvwm_debug(MyName, ", size %ux%u, done\n", x, y);
#endif
}
