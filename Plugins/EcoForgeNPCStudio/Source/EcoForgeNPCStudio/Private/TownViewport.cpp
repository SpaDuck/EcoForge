#include "TownViewport.h"
#include "Town/TownArea.h"
#include "Town/TownWorldObject.h"
#include "Town/TownNPCSpawner.h"
#include "Town/TownTags.h"
#include "Ecology/EcoUiStyle.h"
#include "CanvasItem.h"
#include "CanvasTypes.h"
#include "Components/BoxComponent.h"
#include "Editor.h"
#include "EditorModeManager.h"
#include "EdModeInteractiveToolsContext.h"
#include "EngineUtils.h"
#include "Engine/Engine.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "LevelEditor.h"
#include "LevelEditorViewport.h"
#include "SceneView.h"
#include "ToolContextInterfaces.h"

namespace TownViewport
{
namespace
{
	using V = FVector2D;
	const FLinearColor Ink(.004f,.012f,.025f), TownColor(.02f,.98f,.68f), ShopColor(1.f,.61f,.055f);
	const FLinearColor AreaColor(.72f,.43f,1.f), CampColor(1.f,.21f,.18f);
	const FLinearColor Patrol(.06f,.76f,1.f), Walk(.54f,1.f,.28f), ObjectColor(1.f,.48f,.09f);

	struct FMarker
	{
		AActor* Actor;
		V Point;
		FLinearColor Color;
		double Priority;
		bool bDetail;
		bool bEmphasis;
		bool bOverview;
		FBox2D Card{ForceInit};
	};

	struct FCaption
	{
		FString Type, Name, Tags;
	};

#if WITH_DEV_AUTOMATION_TESTS
	TFunction<void(const FMarker&,const FCaption&,double)> RecordLabel;
#endif

	FCaption Caption(const AActor& Actor)
	{
		FCaption Text;
		if (const auto* Area = Cast<ATownArea>(&Actor))
		{
			Text.Type = Area->IsTown() ? TEXT("TownArea · 城镇") :
				Area->IsShop() ? TEXT("TownArea · 场所") : TEXT("TownArea · 区域");
			if (Area->HasEvents()) Text.Type += TEXT(" · 事件盒");
			Text.Name = Area->PlaceName;
			TArray<FString> Names;
			for (const auto Tag : Area->AreaTags) Names.Add(Tag.ToString());
			Text.Tags = FString::Join(Names, TEXT(" · "));
		}
		else
		{
			const auto& Object = *CastChecked<ATownWorldObject>(&Actor);
			Text.Type = TEXT("TownWorldObject");
			Text.Name = Object.DisplayName;
			if (Object.ObjectTag.IsValid()) Text.Tags = Object.ObjectTag.ToString();
		}
		if (Text.Name.TrimStartAndEnd().IsEmpty()) Text.Name = Actor.GetActorNameOrLabel();
		Text.Name.ReplaceInline(TEXT("\n"),TEXT(" "));
		Text.Name.ReplaceInline(TEXT("\r"),TEXT(" "));
		if (Text.Tags.IsEmpty()) Text.Tags = TEXT("未配置 Tag");
		return Text;
	}

	FLinearColor ColorOf(const ATownWorldObject& O)
	{
		if (O.ObjectTag == TownTags::World_PatrolPoint_Town) return Patrol;
		if (O.ObjectTag == TownTags::World_WalkPoint_Town) return Walk;
		if (O.ObjectTag == TownTags::World_Camp_Bandit || O.ObjectTag == TownTags::World_RaidTarget_Town) return CampColor;
		return ObjectColor;
	}

	// Screen-space distances use the same units for the visible and hit-proxy passes.
	class FOverlay
	{
		FCanvas& Canvas;
		const FSceneView& View;
		const double DPI;
		const V Size;
		const V Mouse;
		const uint64 HiddenMask;
		const bool bStreetView;
		const ATownArea* FocusArea = nullptr;
		TArray<FMarker> Marks;
		TArray<FBox2D> Taken;

		bool Visible(const AActor& Actor) const
		{
			return !Actor.IsHiddenEd() && !(Actor.HiddenEditorViews & HiddenMask) &&
				Actor.GetRootComponent() && Actor.GetRootComponent()->IsRegistered();
		}

		bool Project(const FVector& P, V& Out) const
		{
			const auto Clip = View.WorldToScreen(P);
			if (Clip.W <= 0. || !View.ScreenToPixel(Clip, Out)) return false;
			Out /= DPI;
			return Out.X >= 0 && Out.Y >= 0 && Out.X < Size.X && Out.Y < Size.Y;
		}

		double PixelsPerMeter(const FVector& Point) const
		{
			const double W = View.WorldToScreen(Point).W;
			return W > 0 ? Size.X * 50. * View.ViewMatrices.GetProjectionMatrix().M[0][0] / W : 0.;
		}

		void Line(const V& A, const V& B, FLinearColor Color, float Width)
		{
			FCanvasLineItem Item(A,B);
			Item.LineThickness = Width;
			Item.SetColor(Color);
			Canvas.DrawItem(Item);
		}

		void Tile(V At, V Extent, FLinearColor Color)
		{
			FCanvasTileItem Item(At,Extent,Color);
			Item.BlendMode = Canvas.IsHitTesting() ? SE_BLEND_Opaque : SE_BLEND_Translucent;
			Canvas.DrawItem(Item);
		}

		// Clip a box edge before dividing by W. This keeps the border stable while flying
		// through a place, even when both of its corners are outside the viewport.
		void Edge(FVector4 A, FVector4 B, FLinearColor Color, float Width)
		{
			if (Canvas.IsHitTesting()) return;
			const auto Clip = [&](double Start, double End)
			{
				if (Start < 0. && End < 0.) return false;
				if (Start < 0. || End < 0.)
				{
					const auto P = A + (B-A)*(Start/(Start-End));
					if (Start < 0.) A=P;
					else B=P;
				}
				return true;
			};
			if (!Clip(A.W-.01,B.W-.01) || !Clip(A.W-A.X,B.W-B.X) || !Clip(A.W+A.X,B.W+B.X) ||
				!Clip(A.W-A.Y,B.W-B.Y) || !Clip(A.W+A.Y,B.W+B.Y)) return;
			V From, To;
			if (!View.ScreenToPixel(A,From) || !View.ScreenToPixel(B,To)) return;
			From /= DPI;
			To /= DPI;
			if ((To-From).SizeSquared() < 1.) return;
			Line(From,To,Ink,Width+1.6f);
			Line(From,To,Color,Width);
		}

		void DrawArea(ATownArea& Area)
		{
			const UBoxComponent* Box = Area.BoundsBox;
			if (!Box || !Visible(Area) || !View.ViewFrustum.IntersectBox(Box->Bounds.Origin,Box->Bounds.BoxExtent)) return;
			const bool Selected = Area.IsSelected();
			const bool Town = Area.IsTown(), Shop = Area.IsShop();
			const bool Camp = Area.AreaTags.HasTagExact(FGameplayTag::RequestGameplayTag("Area.BanditCamp",false));
			const FLinearColor Tint = Town ? TownColor : Shop ? ShopColor : Camp ? CampColor : AreaColor;
			const FVector E = Box->GetUnscaledBoxExtent();
			const double Zoom = PixelsPerMeter(Box->GetComponentLocation());
			const bool Overview = Zoom < 10.;
			const auto Point = [&](int I, double Height)
			{
				return Box->GetComponentTransform().TransformPosition(
					FVector((I==0 || I==3) ? -E.X : E.X, I<2 ? -E.Y : E.Y, Height * E.Z));
			};
			// Cut through the true oriented box. Lower the cut at eye level to clear NPC plates.
			// Selecting the actor reveals both height limits and all four uprights.
			const bool Aux = !Town && !Shop && !Camp;
			if (!Selected)
			{
				if (FocusArea && &Area!=FocusArea && (!Shop || !Area.Contains(View.ViewLocation))) return;
				if (Aux && Zoom < 18.) return;
				if (bStreetView && Zoom < 16. && !Area.Contains(View.ViewLocation)) return;
				if (bStreetView && Town && Area.Contains(View.ViewLocation)) return;
			}
			const double Slice = bStreetView && !Selected ? -.2 : 0.;
			for (int I=0; I<4; ++I)
			{
				const int Next=(I+1)%4;
				const auto Corner = [&](int J,double Height) { return View.WorldToScreen(Point(J,Height)); };
				Edge(Corner(I,Slice),Corner(Next,Slice),Selected ? FLinearColor::White : Tint,Selected ? 3.f : Aux ? 1.f : 2.f);
				if (Selected)
				{
					for (const int H : {-1,1}) Edge(Corner(I,H),Corner(Next,H),Tint,2.f);
					Edge(Corner(I,-1),Corner(I,1),Tint,1.5f);
				}
			}
			V Anchor = V::ZeroVector;
			const bool bCenterVisible = Project(Box->GetComponentLocation(),Anchor);
			if (!Selected && !bCenterVisible) return;
			// Keep area labels clear of doorways and the NPCs in the centre of the shop.
			const bool LowerEdge = Overview && !Town && Anchor.Y > Size.Y*.5;
			V Best = Anchor;
			bool Found = bCenterVisible;
			for (int I=0; I<4; ++I)
			{
				V P;
				if (!Project((Point(I,Slice)+Point((I+1)%4,Slice))*.5,P)) continue;
				if (!Found || (LowerEdge ? P.Y<Size.Y-78 && P.Y>Best.Y : P.Y>88 && P.Y<Best.Y))
				{
					Best=P;
					Found=true;
				}
			}
			if (Found) Add(Area,Best,Tint,Selected || !Aux || Zoom>=35.,Town ? 44. : Aux ? 2. : 38.,Overview);
		}

		void Add(AActor& Actor, V Point, FLinearColor Color, bool bDetail, double Priority, bool bOverview=false)
		{
			const bool Hover = (Point-Mouse).SizeSquared()<144.;
			const bool Focus = Hover || Actor.IsSelected();
			Marks.Add({&Actor,Point,Color,Priority+(Hover?2000.:Actor.IsSelected()?1000.:0.),
				bDetail || Focus,Focus,bOverview});
		}

		void Collect(UWorld& World)
		{
			// A close view inside a building must not project the rest of town through its walls.
			if (View.IsPerspectiveProjection())
			{
				const auto Indoor = FGameplayTag::RequestGameplayTag("Area.Indoor",false);
				for (TActorIterator<ATownArea> It(&World); It; ++It)
					if (Visible(**It) && ((It->AreaTags.HasTagExact(Indoor) && It->Contains(View.ViewLocation)) ||
						(bStreetView && It->IsShop() && It->Contains(View.ViewLocation+View.GetViewDirection()*200.))))
					{
						FocusArea=*It;
						break;
					}
			}
			for (TActorIterator<ATownArea> It(&World); It; ++It) DrawArea(**It);
			for (TActorIterator<ATownWorldObject> It(&World); It; ++It)
			{
				if (!Visible(**It)) continue;
				const auto P = It->GetActorLocation();
				V Anchor;
				if (!Project(P+FVector(0,0,6),Anchor)) continue;
				const double Zoom = PixelsPerMeter(P);
				if (!It->IsSelected() && ((FocusArea && !FocusArea->Contains(P)) ||
					(bStreetView && FVector::DistSquared(P,View.ViewLocation)>FMath::Square(3200.)))) continue;
				Add(**It,Anchor,ColorOf(**It),Zoom>=22.,FMath::Min(Zoom,100.),Zoom<10.);
			}
			// Reserve the existing two-line NPC plates, especially for smiths and innkeepers
			// whose spawner and workstation can have the same XY position.
			for (TActorIterator<ATownNPCSpawner> It(&World); It; ++It)
			{
				if (!Visible(**It)) continue;
				const FVector P = It->GetActorLocation()+FVector(0,0,185);
				V Center;
				if (!Project(P,Center)) continue;
				const double Zoom = PixelsPerMeter(P);
				if (Zoom < 12.) continue;
				const V Half(Zoom*.65+3.,Zoom*.22+3.);
				Taken.Add(FBox2D(Center-Half,Center+Half));
			}
		}

		bool Layout(FMarker& M, double Width)
		{
			const V Extent(Width,57.);
			const V Half = Extent*.5;
			if (Size.X < Width+8 || Size.Y < Extent.Y+45) return false;
			const bool Town = M.bOverview && M.Actor->IsA<ATownArea>() && CastChecked<ATownArea>(M.Actor)->IsTown();
			const double Side = M.bOverview && !Town && M.Point.Y>Size.Y*.5 ? 1. : -1.;
			const V Offsets[] = {{0,-64},{-Half.X-18,-31},{Half.X+18,-31},{0,58},
				{-Half.X-20,-93},{Half.X+20,-93},{0,-128},{0,124}};
			const auto Place = [&](V Offset)
			{
				V A = M.Point+Offset-Half;
				A.X = FMath::RoundToDouble(FMath::Clamp(A.X,4.,Size.X-Width-4.));
				A.Y = FMath::RoundToDouble(FMath::Clamp(A.Y,40.,Size.Y-Extent.Y-5.));
				return FBox2D(A,A+Extent);
			};
			const auto TryPlace = [&](V Offset, double Margin)
			{
				const auto Rect = Place(Offset);
				const auto Clear = Rect.ExpandBy(Margin);
				if (Taken.ContainsByPredicate([&](const FBox2D& Other){return Rect.ExpandBy(3.).Intersect(Other);})) return false;
				if (Marks.ContainsByPredicate([&](const FMarker& Other){return Clear.IsInside(Other.Point);})) return false;
				M.Card=Rect;
				return true;
			};
			if (M.bOverview)
			{
				// Spread area captions into the margins before filling the town centre.
				for (double Y : {Town ? 142. : 67.,133.,199.})
					for (double X : {0.,-44.,44.,-88.,88.,-132.,132.})
						if (TryPlace(V(X,Y*Side),8.)) return true;
			}
			for (const V Offset : Offsets)
				if (TryPlace(Offset,6.)) return true;
			if (!M.bEmphasis) return false;
			M.Card=Place(M.Point.Y>105 ? Offsets[0] : Offsets[3]);
			return true;
		}

		void Paint()
		{
			if (Marks.IsEmpty()) return;
			const static FSlateFontInfo Title = FEcoUiStyle::MakeFont(9,true);
			const static FSlateFontInfo Name = FEcoUiStyle::MakeFont(11,true);
			const static FSlateFontInfo Tag = FEcoUiStyle::MakeFont(9);
			const auto Measure = FSlateApplication::Get().GetRenderer()->GetFontMeasureService();
			Marks.StableSort([](const FMarker& A, const FMarker& B){ return A.Priority>B.Priority; });
			TArray<TPair<int32,FCaption>> Labels;
			const int32 Limit = FMath::Clamp(int32(Size.X*Size.Y/51000.),5,40);
			// Bound layout work even when hundreds of markers project onto the same few pixels.
			int32 Attempts = Limit*5;
			for (int32 I=0; I<Marks.Num() && Attempts>0 && Labels.Num()<Limit; ++I)
			{
				auto& M = Marks[I];
				if (!M.bDetail) continue;
				--Attempts;
				auto Text = Caption(*M.Actor);
				const double Width = FMath::Clamp(18.+FMath::Max3(
					Measure->Measure(Text.Name,Name).X,Measure->Measure(Text.Tags,Tag).X,
					Measure->Measure(Text.Type,Title).X),132.,M.bEmphasis ? 400. : 232.);
				if (!Layout(M,Width)) continue;
				Taken.Add(M.Card);
				Labels.Emplace(I,MoveTemp(Text));
				if (!Canvas.IsHitTesting())
				{
					const V End = M.Card.GetClosestPointTo(M.Point);
					Line(M.Point,End,Ink,3.f);
					Line(M.Point,End,M.Color,1.5f);
				}
			}
			for (int32 I=Marks.Num()-1; I>=0; --I)
			{
				const auto& M = Marks[I];
				const double R = M.bEmphasis ? 7. : M.Card.bIsValid ? 5. : M.bOverview ? 3. : 4.;
				if (Canvas.IsHitTesting())
				{
					if (M.Actor->IsSelected()) continue; // leave the transform widget accessible
					Canvas.SetHitProxy(new HActor(M.Actor,nullptr));
					Tile(M.Point-V(6,6),V(12,12),Ink);
					Canvas.SetHitProxy(nullptr);
					continue;
				}
				Tile(M.Point-V(R+1,R+1),V(2*R+2,2*R+2),Ink);
				Tile(M.Point-V(R,R),V(2*R,2*R),M.Color);
				if (R>3.) Tile(M.Point-V(2,2),V(4,4),M.bEmphasis ? FLinearColor::White : Ink);
			}
			for (int32 I=Labels.Num()-1; I>=0; --I)
			{
				const auto& M = Marks[Labels[I].Key];
				const auto& Text = Labels[I].Value;
				const V Pos = M.Card.Min, Extent = M.Card.GetSize();
#if WITH_DEV_AUTOMATION_TESTS
				if (RecordLabel && !Canvas.IsHitTesting()) RecordLabel(M,Text,DPI);
#endif
				if (Canvas.IsHitTesting())
				{
					Canvas.SetHitProxy(new HActor(M.Actor,nullptr));
					Tile(Pos,Extent,Ink);
					Canvas.SetHitProxy(nullptr);
					continue;
				}
				const double Border = M.bEmphasis ? 2. : 1.;
				Tile(Pos,Extent,M.bEmphasis ? FLinearColor::White : M.Color);
				Tile(Pos+V(Border,Border),Extent-V(2*Border,2*Border),Ink);
				const auto Row = [&](const FString& Value,const FSlateFontInfo& Font,float Y,FLinearColor Color)
				{
					FCanvasTextItem Item(Pos+V(Extent.X*.5,Y),FText::FromString(Value),Font,Color);
					// UE 5.5 requires a runtime UFont even with an explicit Slate typeface.
					Item.Font = GEngine->GetMediumFont();
					Item.bCentreX = Item.bCentreY = true;
					Item.Scale.X = FMath::Min(1.,(Extent.X-10.)/FMath::Max(1.,double(Measure->Measure(Value,Font).X)));
					Canvas.DrawItem(Item);
				};
				Row(Text.Type,Title,10,FLinearColor(1.f,.72f,.14f));
				Row(Text.Name,Name,28,FLinearColor::White);
				Row(Text.Tags,Tag,46,M.Color);
			}
		}

	public:
		FOverlay(FCanvas& InCanvas, const FSceneView& InView, const FLevelEditorViewportClient& Client)
			: Canvas(InCanvas), View(InView), DPI(Canvas.GetDPIScale()),
			Size(V(View.UnscaledViewRect.Max)/DPI),
			Mouse(V(Client.Viewport->GetMouseX(),Client.Viewport->GetMouseY())/DPI),
			HiddenMask(Client.ViewIndex>=0 && Client.ViewIndex<64 ? (uint64(1)<<Client.ViewIndex) : 0),
			bStreetView(View.IsPerspectiveProjection() && View.GetViewDirection().Z>-.35)
		{
			Collect(*Client.GetWorld());
			Paint();
		}
	};

	void Draw(FCanvas* Canvas, IToolsContextRenderAPI* API)
	{
		const FSceneView* View = API ? API->GetSceneView() : nullptr;
		if (!GEditor || !Canvas || !View || !View->Family->EngineShowFlags.Editor || !FSlateApplication::IsInitialized()) return;
		for (auto* Client : GEditor->GetLevelViewportClients())
		{
			if (!Client || !Client->Viewport || View->Drawer!=Client) continue;
			const UWorld* World = Client->GetWorld();
			if (!Client->IsInGameView() && World && World->WorldType==EWorldType::Editor && !World->bIsTearingDown)
			{
				FOverlay Overlay(*Canvas,*View,*Client);
			}
			break;
		}
	}

	TWeakObjectPtr<UModeManagerInteractiveToolsContext> Context;
	FDelegateHandle Created, DrawHandle;

	void Attach(TSharedPtr<ILevelEditor> Editor)
	{
		if (!Editor.IsValid() || Context.IsValid()) return;
		Context = GLevelEditorModeTools().GetInteractiveToolsContext();
		if (Context.IsValid()) DrawHandle = Context->OnDrawHUD.AddStatic(&Draw);
	}
}

void Start()
{
	auto& Module = FModuleManager::LoadModuleChecked<FLevelEditorModule>("LevelEditor");
	Created = Module.OnLevelEditorCreated().AddStatic(&Attach);
	Attach(Module.GetFirstLevelEditor());
}

void Stop()
{
	if (auto* Module = FModuleManager::GetModulePtr<FLevelEditorModule>("LevelEditor"))
		Module->OnLevelEditorCreated().Remove(Created);
	if (Context.IsValid()) Context->OnDrawHUD.Remove(DrawHandle);
	Context.Reset();
}
}

#if WITH_DEV_AUTOMATION_TESTS
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"
#include "Misc/AutomationTest.h"
#include "ImageUtils.h"
#include "Engine/BookMark.h"
#include "GameFramework/WorldSettings.h"

namespace TownViewport
{
	class FViewCheck : public IAutomationLatentCommand
	{
		FAutomationTestBase* Test;
		int32 Step = 0;
		int32 Frames = 0;
		FVector InitialPosition;
		FRotator InitialRotation;
		bool bGame = false;
	public:
		explicit FViewCheck(FAutomationTestBase* InTest) : Test(InTest) {}

		virtual bool Update() override
		{
			auto* Client = GCurrentLevelEditingViewportClient;
			if (!Test->TestTrue(TEXT("Level viewport"),Client && Client->Viewport && Client->IsPerspective())) return true;
			auto* Viewport = Client->Viewport;
			const auto& Bookmarks = Client->GetWorld()->GetWorldSettings()->GetBookmarks();
			const int32 Views[] = {1,2,7,8,7};
			if (Step==0 && Frames==0)
			{
				InitialPosition=Client->GetViewLocation();
				InitialRotation=Client->GetViewRotation();
				bGame=Client->IsInGameView();
				Test->TestTrue(TEXT("Interactive tools HUD attached"),Context.IsValid() && DrawHandle.IsValid());
			}
			const int32 Index = Views[Step];
			if (!Bookmarks.IsValidIndex(Index) || !Cast<UBookMark>(Bookmarks[Index]))
			{
				Test->AddError(TEXT("Twinford bookmark missing"));
				return true;
			}
			auto* Bookmark = CastChecked<UBookMark>(Bookmarks[Index]);
			const bool bGameView = Step==4;
			if (Frames++==0)
			{
				if (Client->IsInGameView()!=bGameView) Client->SetGameView(bGameView);
				Client->SetViewLocation(Bookmark->Location);
				Client->SetViewRotation(Bookmark->Rotation);
				Client->Invalidate();
			}
			if (Frames<12) return false;
			const auto Size = Viewport->GetSizeXY();
			TWeakObjectPtr<AActor> Click;
			FIntPoint Pixel(-1,-1);
			double Scale=1.;
			int32 Count=0;
			const FGameplayTag Wanted = Index==7 ? TownTags::Interact_Forge :
				Index==8 ? TownTags::Interact_TavernSeat : TownTags::World_PatrolPoint_Town;
			RecordLabel = [&](const FMarker& M,const FCaption& Text,double DPI)
			{
				++Count;
				const auto* Object = Cast<ATownWorldObject>(M.Actor);
				const auto* Area = Cast<ATownArea>(M.Actor);
				if (Index==1 ? Area && Area->IsTown() : Object && Object->ObjectTag==Wanted)
				{
					Click=M.Actor;
					Scale=DPI;
					Pixel=(M.Card.GetCenter()*DPI).IntPoint();
					Test->TestTrue(TEXT("Actual type, authored name and gameplay tag"),
						Area ? Text.Type.StartsWith(TEXT("TownArea")) && Text.Name==Area->PlaceName && Text.Tags==TEXT("Area.Town") :
						Text.Type==TEXT("TownWorldObject") && Text.Name==Object->DisplayName && Text.Tags==Wanted.ToString());
				}
			};
			Viewport->Draw();
			RecordLabel=nullptr;
			Test->AddInfo(FString::Printf(TEXT("View %d · %d x %d · %d cards"),Step,Size.X,Size.Y,Count));
			const bool SavePictures=FParse::Param(FCommandLine::Get(),TEXT("TownViewportScreenshots"));
			if (Click.IsValid() || SavePictures)
			{
				TArray<FColor> Pixels;
				const bool Read = Viewport->ReadPixels(Pixels) && Pixels.Num()==Size.X*Size.Y;
				Test->TestTrue(TEXT("Viewport readback"),Read);
				if (Read && Click.IsValid())
				{
					// A plate and a valid hit proxy alone do not prove the Chinese text rendered.
					for (int Row : {-18,0,18})
					{
						int Bright=0;
						const int Center=Pixel.Y+FMath::RoundToInt(Row*Scale);
						for (int Y=Center-int(6*Scale); Y<Center+int(6*Scale); ++Y)
							for (int X=Pixel.X-int(46*Scale); X<Pixel.X+int(46*Scale); ++X)
								if (X>=0 && X<Size.X && Y>=0 && Y<Size.Y)
								{
									const auto& P=Pixels[Y*Size.X+X];
									if (FMath::Max3(P.R,P.G,P.B)>135) ++Bright;
								}
						Test->TestTrue(TEXT("Visible lettering on each of the three rows"),Bright>12);
					}
				}
				if (Read && SavePictures)
				{
					for (auto& P : Pixels) P.A=255;
					TArray64<uint8> Bytes;
					FImageUtils::PNGCompressImageArray(Size.X,Size.Y,Pixels,Bytes);
					FFileHelper::SaveArrayToFile(Bytes,*(FPaths::ProjectLogDir()/FString::Printf(TEXT("MarkerView-%d.png"),Step)));
				}
			}
			if (bGameView) Test->TestEqual(TEXT("No overlays in Game View"),Count,0);
			else if (Test->TestTrue(FString::Printf(TEXT("Expected card at viewpoint %d"),Index),Click.IsValid()))
			{
				Viewport->InvalidateHitProxy();
				auto* Hit=Viewport->GetHitProxy(Pixel.X,Pixel.Y);
				Test->TestTrue(TEXT("Card picks the corresponding actor"),
					Hit && Hit->IsA(HActor::StaticGetType()) && static_cast<HActor*>(Hit)->Actor==Click.Get());
			}
			Frames=0;
			if (++Step<UE_ARRAY_COUNT(Views)) return false;
			if (Client->IsInGameView()!=bGame) Client->SetGameView(bGame);
			Client->SetViewLocation(InitialPosition);
			Client->SetViewRotation(InitialRotation);
			Client->Invalidate();
			return true;
		}
	};

	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FTownViewportTest,"EcoForge.Studio.ViewportMarkers",
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
	bool FTownViewportTest::RunTest(const FString& Parameters)
	{
		if (!TestNull(TEXT("Run outside PIE"),AutomationCommon::GetAnyGameWorld())) return false;
		ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/EcoForge/Maps/L_EcoForge_Twinford")));
		ADD_LATENT_AUTOMATION_COMMAND(FViewCheck(this));
		return true;
	}
}
#endif
