// Console-only development commands. This target never starts the reader,
// opens a library, installs an extension or dispatches an effect.
#include "core/LocalExtensions.h"
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <cstdio>

using namespace Qt::StringLiterals;
using mread::LocalExtensions;

namespace {
int reply(const QJsonObject &out, int status=0)
{
    const auto data=QJsonDocument(out).toJson(QJsonDocument::Indented);
    if (fwrite(data.constData(),1,size_t(data.size()),stdout)!=size_t(data.size())) return 3;
    return status;
}
int fail(const QString &message)
{
    return reply({{u"ok"_s,false},{u"error"_s,message}},2);
}
QJsonObject readObject(const QString &path,QString &error)
{
    QFile file(path);
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly) || file.size()>(1<<20)) {
        error=u"Expected a readable JSON file of at most 1 MiB."_s;
        return {};
    }
    QJsonParseError parse;
    const auto tree=QJsonDocument::fromJson(file.read((1<<20)+1),&parse);
    if (!tree.isObject()) {
        error=u"Expected a JSON object. Byte %1. %2"_s.arg(parse.offset).arg(parse.errorString());
        return {};
    }
    return tree.object();
}
}

int main(int argc,char **argv)
{
    QCoreApplication app(argc,argv);
    const auto args=app.arguments();
    const auto verb=args.value(1);
    if (args.size()==1 || verb==u"--help") {
        std::puts("MoRead extension SDK 2\n"
                  "  moread_sdk new <id> <new.moread.json>\n"
                  "  moread_sdk check <manifest>\n"
                  "  moread_sdk preview <manifest> <action-id> [fields.json]\n"
                  "Output is UTF-8 JSON. Preview never invokes the action.");
        return 0;
    }
    if (verb==u"new" && args.size()==4) {
        QJsonObject action{{u"id"_s,u"quote"_s},{u"label"_s,u"Review quote"_s},
                           {u"type"_s,u"show"_s},{u"template"_s,u"{{selection}}\n{{title}} · {{page}}"_s}};
        QJsonObject plugin{{u"schema"_s,u"moread/commands-2"_s},{u"id"_s,args.at(2)},
             {u"name"_s,args.at(2).left(48)},{u"version"_s,u"1.0.0"_s},
             {u"permissions"_s,QJsonArray{u"selection.read"_s,u"metadata.read"_s}},
             {u"actions"_s,QJsonArray{action}}};
        const auto error=LocalExtensions::validate(plugin);
        if (!error.isEmpty()) return fail(error);
        QFile out(args.at(3));
        if (!out.fileName().endsWith(u".moread.json",Qt::CaseInsensitive) ||
            !out.open(QIODevice::WriteOnly|QIODevice::NewOnly)) return fail(u"Choose a new .moread.json file."_s);
        const auto data=QJsonDocument(plugin).toJson();
        if (out.write(data)!=data.size() || !out.flush()) {
            out.remove();
            return fail(u"Cannot write the manifest."_s);
        }
        return reply({{u"ok"_s,true},{u"id"_s,args.at(2)},{u"file"_s,args.at(3)}});
    }
    if (!((verb==u"check" && args.size()==3) || (verb==u"preview" && (args.size()==4 || args.size()==5))))
        return fail(u"Invalid arguments. Run moread_sdk --help."_s);
    QString error;
    const auto plugin=readObject(args.at(2),error);
    if (error.isEmpty()) error=LocalExtensions::validate(plugin);
    if (!error.isEmpty()) return fail(error);
    auto summary=QJsonObject::fromVariantMap(LocalExtensions::describe(plugin));
    summary.insert(u"ok"_s,true);
    if (verb==u"check") return reply(summary);
    QVariantMap fields{{u"title"_s,u"Tide tables"_s},{u"author"_s,u"Sample"_s},{u"page"_s,7},
        {u"chapter"_s,u"Estuary"_s},{u"format"_s,u"EPUB"_s},{u"selection"_s,u"High water"_s},
        {u"date"_s,u"2026-01-01"_s}};
    if (args.size()==5) {
        fields=readObject(args.at(4),error).toVariantMap();
        if (!error.isEmpty()) return fail(error);
    }
    const auto selection=fields.value(u"selection"_s).toString().trimmed();
    fields.insert(u"selection"_s,selection);
    fields.insert(u"quote"_s,QString(selection).replace(u'\n',u"\n> "_s));
    int index=0;
    for (const auto &value:plugin.value(u"actions").toArray()) {
        const auto action=value.toObject();
        const auto id=plugin.value(u"schema").toString()==u"moread/commands-2"?
                      action.value(u"id").toString():QString::number(index++);
        if (id!=args.at(3)) continue;
        const auto pattern=action.value(u"template").toString();
        auto result=LocalExtensions::expandTemplate(pattern,fields);
        const auto type=action.value(u"type").toString();
        if (!pattern.isEmpty() && result.isEmpty()) return fail(u"Template output is empty or too long."_s);
        if (type==u"glossary") {
            const auto words=action.value(u"entries").toObject();
            for (auto it=words.begin();it!=words.end();++it)
                if (selection.compare(it.key(),Qt::CaseInsensitive)==0) { result=it.value().toString(); break; }
        } else if (type==u"search") result=result.simplified();
        else if (type==u"lookup") result=selection;
        return reply({{u"ok"_s,true},{u"executed"_s,false},{u"action"_s,id},{u"type"_s,type},
                      {u"permissions"_s,summary.value(u"permissions")},{u"text"_s,result},
                      {u"formats"_s,action.value(u"formats")},{u"layout"_s,action.value(u"layout")}});
    }
    return fail(u"Unknown action ID."_s);
}
