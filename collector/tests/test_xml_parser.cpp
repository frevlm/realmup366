#include "xml_parser.hpp"

#include <iostream>
#include <stdexcept>

namespace {

void require(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

void test_report() {
  const char* paper = R"xml(<elements>
    <element id="title" type="0"><element_caption>Paper caption</element_caption></element>
    <element id="s" type="2"><section_text>听力与填空</section_text></element>
    <element id="g" type="1">
      <element_text><![CDATA[<img media="audio" url="/dialogue.mp3">Read this.]]></element_text>
      <qlib_qst_type_name>听力长对话</qlib_qst_type_name>
      <attachment><![CDATA[<root><paragraph pre="A"><sentences><content>Hello!</content></sentences></paragraph></root>]]></attachment>
    </element>
    <element id="q1" type="3">
      <ref_section_id>s</ref_section_id><ref_sub_id>g</ref_sub_id>
      <question_no2>1</question_no2><question_type>1</question_type><question_score>2</question_score>
      <question_text><![CDATA[What did A say?]]></question_text>
      <options><option id="A">Hello!</option><option id="B">Bye.</option></options>
    </element>
    <element id="q2" type="3">
      <ref_section_id>s</ref_section_id><question_no2>2</question_no2><question_type>4</question_type>
      <question_score>2</question_score><question_text><![CDATA[It is {{1}} &amp; {{2}}.]]></question_text>
      <options><option id="1"/><option id="2"/></options>
    </element>
    <element id="q3" type="3">
      <question_type>18</question_type><question_text>Continue the story.</question_text>
      <options><option id="1" direction="First sentence."></option></options>
    </element>
  </elements>)xml";
  const char* answers = R"xml(<elements>
    <element id="q1"><answers><![CDATA[A]]></answers><analysis><![CDATA[<p>A greeted B.</p>]]></analysis></element>
    <element id="q2"><answers><answer id="1">warm</answer><answer id="2">bright</answer></answers></element>
  </elements>)xml";
  const char* submitted = R"xml(<elements>
    <element id="q1"><answers>'<![CDATA[B]]>'</answers></element>
    <element id="q2"><answers><answer id="1">cold</answer><answer id="2">bright</answer></answers></element>
  </elements>)xml";
  const char* marks = R"xml(<elements>
    <element id="q1"><mark_data><score>0</score><result>2</result></mark_data></element>
    <element id="q2">
      <mark_data id="1"><score>0</score><result>2</result></mark_data>
      <mark_data id="2"><score>1</score><result>1</result></mark_data>
    </element>
  </elements>)xml";
  json report = {{"data", {
      {"studyTaskName", "Synthetic report"}, {"courseName", "English"},
      {"paperInfo", {{"paperData", paper}, {"answerData", answers}, {"cdnPrefix", "https://example.test/"}}},
      {"userAnswer", {{"answerData", submitted}, {"markData", marks}, {"score", 1}}},
  }}};
  auto payload = up366::collector::parse_report_v2(report, "task-1", "", "https://example.test/report");
  require(payload.has_value(), "structured report should be imported");
  require(payload->at("title") == "Synthetic report", "report title takes precedence");
  report["data"].erase("studyTaskName");
  const auto without_title = up366::collector::parse_report_v2(report, "task-1");
  require(without_title && without_title->at("title") == "Paper caption", "paper caption fallback");
  require(payload->at("sourceKey") == "task-1" && payload->at("score") == 1, "report metadata");
  const auto& sections = payload->at("sections");
  const auto& listening = sections.at(0).at("questions").at(0);
  require(listening.at("type") == "听力长对话", "inherited group type");
  require(listening.at("transcript") == "A: Hello!", "inherited transcript");
  require(listening.at("media").at("audio").at(0).at("url") == "https://example.test/dialogue.mp3", "relative media URL");
  require(listening.at("options").size() == 2 && listening.at("answer") == "A", "options and answer");
  require(listening.at("analysis") == "A greeted B." && listening.at("isWrong") == true, "analysis and grading");
  require(listening.at("stem") == "Read this.\n\nWhat did A say?\n\n我的作答：B", "group and submitted answer");

  const auto& blanks = sections.at(0).at("questions").at(1);
  require(blanks.at("stemBlank") == "It is ____(1)____ & ____(2)____.", "blank placeholders");
  require(blanks.at("answer") == "1- warm, 2- bright", "numbered answers");
  require(blanks.at("blanks").at(0).at("status") == "error" &&
          blanks.at("blanks").at(1).at("status") == "right", "per-blank grading");
  require(blanks.at("options").empty() && blanks.at("score") == 1, "bank placeholders and total score");

  const auto& writing = sections.at(1).at("questions").at(0);
  require(writing.at("type") == "读后续写" && writing.at("options").at(0).at("content") == "First sentence.", "writing prompt");
}

} // namespace

int main() {
  try {
    test_report();
    require(!up366::collector::parse_report_v2(json{{"data", {{"paperInfo", json::object()}}}}, "vocab-pk"),
            "a report without a structured paper should be skipped");
    require(up366::collector::extract_transcript_from_attachment(
        "%3Cparagraph+pre%3D%22A%22%3E%3Csentences%3E%3Ccontent%3EIt%u2019s+fine."
        "%3C%2Fcontent%3E%3C%2Fsentences%3E%3C%2Fparagraph%3E") == "A: It’s fine.",
        "URL-encoded transcript");
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
