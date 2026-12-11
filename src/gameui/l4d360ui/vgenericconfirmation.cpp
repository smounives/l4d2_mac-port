//========= Copyright © 1996-2008, Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
//=====================================================================================//

#include <limits.h>
#include "uigamedata.h"

#include "vgui_controls/label.h"
#include "vgui/isurface.h"
#include "vgui/ipanel.h"
#include "vfooterpanel.h"
#include "inputsystem/iinputsystem.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

using namespace vgui;
using namespace L4D360UI;

int GenericConfirmation::sm_currentUsageId = 0;

GenericConfirmation::Data_t::Data_t() : 
	pWindowTitle( NULL ),
	pWindowTitleW( NULL ),
	pMessageText( NULL ),
	pMessageTextW( NULL ),
	bOkButtonEnabled( false ),
	pfnOkCallback( NULL ),
	bCancelButtonEnabled( false ),
	pfnCancelCallback( NULL ),
	bCheckBoxEnabled( false ),
	pCheckBoxLabelText( NULL ),
	pCheckBoxCvarName( NULL )
{
}

//=============================================================================
GenericConfirmation::GenericConfirmation( Panel *parent, const char *panelName ):
	BaseClass( parent, panelName, true, true, true, true ),
	m_pCheckBox( NULL ),
	m_pWindowTitle( NULL ),
	m_pWindowTitleW( NULL ),
	m_pLblMessage( NULL ),
	m_pLblCheckBox( NULL ),
	m_pIconForwardArrow( NULL ),
	m_pBtnOK( NULL ),
	m_pIconBackArrow( NULL ),
	m_pBtnCancel( NULL ),
	m_data(),
	m_usageId( 0 ),
	m_bNeedsMoveToFront( false )
{
	m_bShouldBeModalInputFocus = true; // Generic confirmation windows are modal

	SetTitle( "", false );
	SetDeleteSelfOnClose( true );
	SetProportional( true );
	SetUpperGarnishEnabled( true );
	SetLowerGarnishEnabled( true );
	SetMoveable( false );

	LoadControlSettings( "Resource/UI/L4D360UI/GenericConfirmation.res" );
	UpdateFooter();
}

//=============================================================================
GenericConfirmation::~GenericConfirmation()
{
	delete m_pLblMessage;
	delete[] m_pWindowTitle;
	delete[] m_pWindowTitleW;
}

//=============================================================================
void GenericConfirmation::OnCommand(const char *command)
{
	if ( Q_stricmp( command, "OK" ) == 0 )
	{
		OnKeyCodePressed( ButtonCodeToJoystickButtonCode( KEY_XBUTTON_A, CL4DBasePanel::GetSingleton().GetLastActiveUserId() ) );
	}
	else if ( Q_stricmp( command, "cancel" ) == 0 )
	{
		OnKeyCodePressed( ButtonCodeToJoystickButtonCode( KEY_XBUTTON_B, CL4DBasePanel::GetSingleton().GetLastActiveUserId() ) );
	}
}

//=============================================================================
void GenericConfirmation::OnKeyCodePressed( KeyCode keycode )
{
	int userId = GetJoystickForCode( keycode );
	vgui::KeyCode code = GetBaseButtonCode( keycode );
	L4D360UI::CL4DBasePanel::GetSingleton().SetLastActiveUserId( userId );
	UpdateFooter();

	switch ( code )
	{
	case KEY_XBUTTON_A:
		if ( m_OkButtonEnabled )
		{
			if ( m_pCheckBox )
			{
				m_pCheckBox->ApplyChanges();
			}

			CL4DBasePanel::GetSingleton().PlayUISound( UISOUND_ACCEPT );
			if ( !NavigateBack() )
			{
				Close();
			}

			if ( m_data.pfnOkCallback != 0 )
			{
				m_data.pfnOkCallback();
			}
		}
		break;

	case KEY_XBUTTON_B:
		if ( m_CancelButtonEnabled )
		{
			if ( m_pCheckBox )
			{
				m_pCheckBox->ApplyChanges();
			}

			CL4DBasePanel::GetSingleton().PlayUISound( UISOUND_BACK );
			if ( !NavigateBack() )
			{
				Close();
			}

			if ( m_data.pfnCancelCallback != 0 )
			{
				m_data.pfnCancelCallback();
			}
		}
		break;
	default:
		BaseClass::OnKeyCodePressed(keycode);
		break;
	}
}

#ifndef _X360
void GenericConfirmation::OnKeyCodeTyped( vgui::KeyCode code )
{
	// For PC, this maps space bar and enter to OK and esc to cancel
	switch ( code )
	{
	case KEY_SPACE:
	case KEY_ENTER:
		return OnKeyCodePressed( ButtonCodeToJoystickButtonCode( KEY_XBUTTON_A, CL4DBasePanel::GetSingleton().GetLastActiveUserId() ) );

	case KEY_ESCAPE:
		return OnKeyCodePressed( ButtonCodeToJoystickButtonCode( KEY_XBUTTON_B, CL4DBasePanel::GetSingleton().GetLastActiveUserId() ) );
	}

	BaseClass::OnKeyTyped( code );
}
#endif

void GenericConfirmation::OnOpen( )
{
	BaseClass::OnOpen();

	m_bNeedsMoveToFront = true;
}

//=============================================================================
void GenericConfirmation::LoadLayout()
{
	BaseClass::LoadLayout();

	UpdateFooter();
}

//=============================================================================
void GenericConfirmation::UpdateFooter()
{
	bool bSteamController = ( g_pInputSystem && g_pInputSystem->IsSteamControllerActive() );

	if ( m_pIconForwardArrow )
		m_pIconForwardArrow->SetVisible( !bSteamController && m_data.bOkButtonEnabled );
	if ( m_pBtnOK )
		m_pBtnOK->SetVisible( !bSteamController && m_data.bOkButtonEnabled );
	if ( m_pIconBackArrow )
		m_pIconBackArrow->SetVisible( !bSteamController && m_data.bCancelButtonEnabled );
	if ( m_pBtnCancel )
		m_pBtnCancel->SetVisible( !bSteamController && m_data.bCancelButtonEnabled );

	CL4DFooterPanel *footer = L4D360UI::CL4DBasePanel::GetSingleton().GetFooterPanel();
	if ( footer )
	{
		CL4DFooterPanel::FooterButtons_t buttons = FB_NONE;
		if ( m_data.bOkButtonEnabled )
			buttons |= FB_ABUTTON;
		if ( m_data.bCancelButtonEnabled )
			buttons |= FB_BBUTTON;
		footer->SetButtons( buttons, FF_AB_ONLY, false );
		footer->SetButtonText( FB_BBUTTON, "#L4D360UI_Cancel" );
		footer->SetButtonText( FB_ABUTTON, "#L4D360UI_OK" );
	}
}

void GenericConfirmation::PaintBackground()
{
	BaseClass::DrawDialogBackground( m_pWindowTitle, m_pWindowTitleW, NULL, NULL, NULL, false, INT_MAX );

	if ( m_bNeedsMoveToFront )
	{
		vgui::ipanel()->MoveToFront( GetVPanel() );
		m_bNeedsMoveToFront = false;
	}
}

//=============================================================================
// returns the usageId, which gets incremented each time this function is called
int GenericConfirmation::SetUsageData( const Data_t & data )
{
	m_data = data;

	if ( m_pLblMessage )
	{
		m_pLblMessage->DeletePanel();
		m_pLblMessage = NULL;
	}

	if ( m_pCheckBox )
	{
		m_pCheckBox->DeletePanel();
		m_pCheckBox = NULL;
	}

	if ( m_pLblCheckBox )
	{
		m_pLblCheckBox->DeletePanel();
		m_pLblCheckBox = NULL;
	}

	delete[] m_pWindowTitle;
	m_pWindowTitle = NULL;

	delete[] m_pWindowTitleW;
	m_pWindowTitleW = NULL;

	if ( data.pWindowTitleW )
	{
		size_t len = wcslen( data.pWindowTitleW );
		m_pWindowTitleW = new wchar_t[len + 1];
		wcscpy( m_pWindowTitleW, data.pWindowTitleW );
	}
	else if ( data.pWindowTitle )
	{
		size_t len = strlen( data.pWindowTitle );
		m_pWindowTitle = new char[len + 1];
		strcpy( m_pWindowTitle, data.pWindowTitle );
	}

	if ( data.pMessageTextW )
		m_pLblMessage = new Label( this, "LblMessage", data.pMessageTextW );
	else
		m_pLblMessage = new Label( this, "LblMessage", data.pMessageText );

	// tell our base version so input is disabled
	m_OkButtonEnabled = data.bOkButtonEnabled;
	m_CancelButtonEnabled = data.bCancelButtonEnabled;

	if ( data.bCheckBoxEnabled && data.pCheckBoxCvarName )
	{
		m_pCheckBox = new CvarToggleCheckButton<CGameUIConVarRef>( 
			this, 
			"CheckButton", 
			"", 
			data.pCheckBoxCvarName, 
			true );
		m_pCheckBox->SetVisible( true );

		m_pLblCheckBox = new Label( this, "LblCheckButton", data.pCheckBoxLabelText );
		m_pLblCheckBox->SetVisible( true );
	}

	if ( UI_IsDebug() )
	{
		Msg( "[L4DUI] GenericConfirmation::SetWindowTitle : %s\n", data.pWindowTitle!=NULL ? data.pWindowTitle : ( data.pWindowTitleW ? "<<WCHARSTR>>" : "<NULL>" ) );
		Msg( "[L4DUI] GenericConfirmation::SetMessageText : %s\n", data.pMessageText!=NULL ? data.pMessageText : ( data.pMessageTextW ? "<<WCHARSTR>>" : "<NULL>" ) );
	}

	// the window may need to be resized.
	LoadLayout();

	return m_usageId = ++sm_currentUsageId;
}


//=============================================================================
void GenericConfirmation::ApplySchemeSettings(IScheme *pScheme)
{
	BaseClass::ApplySchemeSettings(pScheme);

	m_pIconForwardArrow = FindChildByName( "IconForwardArrow" );
	m_pBtnOK = FindChildByName( "BtnOK" );
	m_pIconBackArrow = FindChildByName( "IconBackArrow" );
	m_pBtnCancel = FindChildByName( "BtnCancel" );

	SetPaintBackgroundEnabled( true );

	SetupAsDialogStyle();
}
