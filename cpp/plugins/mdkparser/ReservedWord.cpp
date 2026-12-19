
#include "ReservedWord.h"
#include "tjsGlobalStringMap.h"

namespace AetherKiri::MDKParser {

ReservedWord::ReservedWord() {
	endtrans_ = TJS::TJSMapGlobalStringMap(TJS_N("endtrans"));
	begintrans_ = TJS::TJSMapGlobalStringMap(TJS_N("begintrans"));

	storage_ = TJS::TJSMapGlobalStringMap(TJS_N("storage"));
	type_ = TJS::TJSMapGlobalStringMap(TJS_N("type"));
	name_ = TJS::TJSMapGlobalStringMap(TJS_N("name"));
	value_ = TJS::TJSMapGlobalStringMap(TJS_N("value"));

	tag_ = TJS::TJSMapGlobalStringMap(TJS_N("tag"));
	label_ = TJS::TJSMapGlobalStringMap(TJS_N("label"));
	select_ = TJS::TJSMapGlobalStringMap(TJS_N("select"));
	next_ = TJS::TJSMapGlobalStringMap(TJS_N("next"));
	selopt_ = TJS::TJSMapGlobalStringMap( TJS_N( "selopt" ) );

	attribute_ = TJS::TJSMapGlobalStringMap(TJS_N("attribute"));
	parameter_ = TJS::TJSMapGlobalStringMap(TJS_N("parameter"));
	command_ = TJS::TJSMapGlobalStringMap(TJS_N("command"));
	ref_ = TJS::TJSMapGlobalStringMap(TJS_N("ref"));
	file_ = TJS::TJSMapGlobalStringMap(TJS_N("file"));
	prop_ = TJS::TJSMapGlobalStringMap(TJS_N("prop"));

	trans_ = TJS::TJSMapGlobalStringMap(TJS_N("trans"));
	charname_ = TJS::TJSMapGlobalStringMap(TJS_N("charname"));
	alias_ = TJS::TJSMapGlobalStringMap(TJS_N("alias"));
	description_ = TJS::TJSMapGlobalStringMap(TJS_N("description"));
	text_ = TJS::TJSMapGlobalStringMap(TJS_N("text"));
	image_ = TJS::TJSMapGlobalStringMap(TJS_N("image"));
	target_ = TJS::TJSMapGlobalStringMap(TJS_N("target"));
	if_ = TJS::TJSMapGlobalStringMap(TJS_N("if"));
	cond_ = TJS::TJSMapGlobalStringMap(TJS_N("cond"));
	comment_ = TJS::TJSMapGlobalStringMap(TJS_N("comment"));
	number_ = TJS::TJSMapGlobalStringMap( TJS_N( "number" ) );

	voice_ = TJS::TJSMapGlobalStringMap(TJS_N("voice"));
	time_ = TJS::TJSMapGlobalStringMap(TJS_N("time"));
	wait_ = TJS::TJSMapGlobalStringMap(TJS_N("wait"));
	fade_ = TJS::TJSMapGlobalStringMap(TJS_N("fade"));

	lines_ = TJS::TJSMapGlobalStringMap( TJS_N( "lines" ) );

	ruby_ = TJS::TJSMapGlobalStringMap( TJS_N( "ruby" ) );
	endruby_ = TJS::TJSMapGlobalStringMap( TJS_N( "endruby" ) );
	l_ = TJS::TJSMapGlobalStringMap( TJS_N( "l" ) );
	textstyle_ = TJS::TJSMapGlobalStringMap( TJS_N( "textstyle" ) );
	endtextstyle_ = TJS::TJSMapGlobalStringMap( TJS_N( "endtextstyle" ) );
	inlineimage_ = TJS::TJSMapGlobalStringMap( TJS_N( "inlineimage" ) );
	emoji_ = TJS::TJSMapGlobalStringMap( TJS_N( "emoji" ) );
}

static ReservedWord* gReservedWord = nullptr;
void InitializeReservedWord() {
	if( !gReservedWord ) {
		gReservedWord = new ReservedWord();
	}
}
void FinalizeReservedWord() {
	if( gReservedWord ) {
		delete gReservedWord;
		gReservedWord = nullptr;
	}
}
const ReservedWord* GetRWord() {
	return gReservedWord;
}

} // namespace AetherKiri::MDKParser
